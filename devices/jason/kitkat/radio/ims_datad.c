/* MIUI V5 DPL adapter for Jason's modem-local IPv6 link. */
#include "ims_datad.h"
#include "data.h"
#include "dcm_runtime.h"
#include <arpa/inet.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <linux/sockios.h>
#include <time.h>
#include <unistd.h>
#include <android/log.h>
#include <cutils/properties.h>

#define JDD_GET_HANDLE 0u
#define JDD_START_SERVICE 1u
#define JDD_STOP_SERVICE 2u
#define JDD_RELEASE_HANDLE 3u
#define JDD_EVENT 4u
#define JDD_MODEM_LINK_LOCAL 5u
#define JDD_HEADER_SIZE 12u
#define JDD_GET_HANDLE_BODY 116u
#define JDD_FIXED_BODY 16u
#define JDD_MAX_BODY JDD_GET_HANDLE_BODY
#define JDD_REPLY_BODY 16u
#define JDD_EVENT_BODY 84u
#define JDD_MODEM_LINK_LOCAL_BODY 60u
#define JDD_FRAME_TAIL 1u
#define JDD_REPLY_SIZE (JDD_HEADER_SIZE + JDD_REPLY_BODY + JDD_FRAME_TAIL)
#define JDD_EVENT_SIZE (JDD_HEADER_SIZE + JDD_EVENT_BODY + JDD_FRAME_TAIL)
#define JDD_MAX_HANDLES 10u
#define JDD_STATUS_OK 1u
#define JDD_STATUS_FAILED 0xfff5u
#define JDD_EVENT_ENETISCONN 2u
#define JDD_EVENT_ENETCLOSED 3u

#define JDD_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "jason-ims-datad", __VA_ARGS__)
#define JDD_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "jason-ims-datad", __VA_ARGS__)

struct jdd_handle {
    unsigned id;
    unsigned used;
    unsigned started;
    struct jd_modem_link link;
};

static int listener_fd = -1;
static int started;
static unsigned service_enabled;
static unsigned next_handle = 1;

static unsigned get32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) |
           ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

static void put16(unsigned char *p, unsigned value)
{
    p[0] = (unsigned char)value;
    p[1] = (unsigned char)(value >> 8);
}

static void put32(unsigned char *p, unsigned value)
{
    p[0] = (unsigned char)value;
    p[1] = (unsigned char)(value >> 8);
    p[2] = (unsigned char)(value >> 16);
    p[3] = (unsigned char)(value >> 24);
}

static int read_all(int fd, unsigned char *p, size_t size)
{
    while (size) {
        ssize_t count = read(fd, p, size);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return -1;
        p += count;
        size -= (size_t)count;
    }
    return 0;
}

static int write_all(int fd, const unsigned char *p, size_t size)
{
    while (size) {
        ssize_t count = send(fd, p, size, MSG_NOSIGNAL);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return -1;
        p += count;
        size -= (size_t)count;
    }
    return 0;
}

static int send_reply(int fd, unsigned id, unsigned sequence, unsigned handle,
                      unsigned status)
{
    unsigned char frame[JDD_REPLY_SIZE];
    memset(frame, 0, sizeof(frame));
    put32(frame, id);
    put32(frame + 4, sequence);
    put32(frame + 8, JDD_REPLY_BODY);
    put32(frame + JDD_HEADER_SIZE, handle);
    /* The donor reads status from the low half of the word at body offset 8. */
    put16(frame + JDD_HEADER_SIZE + 8, status);
    return write_all(fd, frame, sizeof(frame));
}

static int send_modem_link_local(int fd, unsigned sequence)
{
    unsigned char reply[JDD_HEADER_SIZE + JDD_MODEM_LINK_LOCAL_BODY] = {0};
    unsigned char *body = reply + JDD_HEADER_SIZE;
    char *address = (char *)body + 12;
    struct in6_addr peer;
    unsigned status = JDD_STATUS_FAILED;

    put32(reply, JDD_MODEM_LINK_LOCAL);
    put32(reply + 4, sequence);
    put32(reply + 8, JDD_MODEM_LINK_LOCAL_BODY);
    if (service_enabled && !jason_dcm_get_link_local(&peer, 2) &&
        inet_ntop(AF_INET6, &peer, address, INET6_ADDRSTRLEN)) {
        put32(body, strlen(address) + 1);
        status = JDD_STATUS_OK;
    }
    put32(body + 8, status);
    JDD_LOGI("DPL modem link-local query result=%s", status == JDD_STATUS_OK ? "available" : "unavailable");
    return write_all(fd, reply, sizeof(reply));
}

/* The donor parses only one frame per recv(). Wait for the preceding
 * synchronous reply to leave the Unix socket before queuing its event. */
static int wait_reply_read(int fd)
{
    struct timespec start, now;
    int pending;
    if (clock_gettime(CLOCK_MONOTONIC, &start)) return -1;
    do {
        if (ioctl(fd, SIOCOUTQ, &pending)) return -1;
        if (pending == 0) return 0;
        struct timespec delay = {0, 5000000};
        nanosleep(&delay, NULL);
        if (clock_gettime(CLOCK_MONOTONIC, &now)) return -1;
    } while ((now.tv_sec - start.tv_sec) * 1000 +
             (now.tv_nsec - start.tv_nsec) / 1000000 < 2000);
    errno = ETIMEDOUT;
    return -1;
}

static int send_event(int fd, unsigned handle, unsigned event,
                      const struct jd_modem_link *link)
{
    unsigned char frame[JDD_EVENT_SIZE];
    char address[46] = {0};
    size_t ifname_length = 0;
    unsigned char *body = frame + JDD_HEADER_SIZE;
    if (event == JDD_EVENT_ENETISCONN) {
        if (!link || !inet_ntop(AF_INET6, link->ipv6, address, sizeof(address))) return -1;
        ifname_length = strnlen(link->ifname, sizeof(link->ifname));
        if (!ifname_length || ifname_length > 12) return -1;
    }
    if (wait_reply_read(fd)) return -1;
    memset(frame, 0, sizeof(frame));
    put32(frame, JDD_EVENT);
    put32(frame + 4, 0);
    put32(frame + 8, JDD_EVENT_BODY);
    put32(body, handle);
    put32(body + 4, event);
    /* The donor treats this word as address-present for ENETISCONN. */
    put32(body + 8, event == JDD_EVENT_ENETISCONN);
    if (event == JDD_EVENT_ENETISCONN) {
        memcpy(body + 16, link->ifname, ifname_length);
        memcpy(body + 29, address, strlen(address));
    }
    return write_all(fd, frame, sizeof(frame));
}

static struct jdd_handle *find_handle(struct jdd_handle *handles, unsigned id)
{
    unsigned i;
    for (i = 0; i < JDD_MAX_HANDLES; ++i)
        if (handles[i].used && handles[i].id == id) return &handles[i];
    return NULL;
}

static struct jdd_handle *allocate_handle(struct jdd_handle *handles)
{
    unsigned i, attempts;
    for (i = 0; i < JDD_MAX_HANDLES; ++i)
        if (!handles[i].used) break;
    if (i == JDD_MAX_HANDLES) return NULL;
    for (attempts = 0; attempts <= JDD_MAX_HANDLES; ++attempts) {
        unsigned candidate = next_handle++;
        if (!next_handle) next_handle = 1;
        if (candidate && !find_handle(handles, candidate)) {
            memset(&handles[i], 0, sizeof(handles[i]));
            handles[i].id = candidate;
            handles[i].used = 1;
            return &handles[i];
        }
    }
    return NULL;
}

static int empty_fixed_tail(const unsigned char *body)
{
    unsigned i;
    for (i = 4; i < JDD_FIXED_BODY; ++i)
        if (body[i]) return 0;
    return 1;
}

static int dpl_request_matches_ims(const unsigned char *body)
{
    const unsigned char *apn = body + 16;
    return get32(body) == 7 && get32(body + 4) == 0 &&
           get32(body + 8) == 2 && get32(body + 12) == 0 && apn[0] == '\0';
}

static int stop_handle(struct jdd_handle *handle)
{
    if (!handle->started) return 0;
    if (jd_datad_release()) return -1;
    handle->started = 0;
    memset(&handle->link, 0, sizeof(handle->link));
    return 0;
}

static int handle_request(int fd, unsigned id, unsigned sequence,
                          unsigned body_size, const unsigned char *body,
                          struct jdd_handle *handles)
{
    struct jdd_handle *handle;
    unsigned request_handle;
    if (id == JDD_GET_HANDLE) {
        if (body_size != JDD_GET_HANDLE_BODY || !service_enabled ||
            !dpl_request_matches_ims(body)) {
            JDD_LOGI("GET_HANDLE rejected length=%u enabled=%u; only donor apn=7 rat=0 IPv6 profile=0 request maps to modem link local",
                     body_size, service_enabled);
            return send_reply(fd, id, sequence, 0, 0xffffu);
        }
        handle = allocate_handle(handles);
        if (!handle) {
            JDD_LOGE("GET_HANDLE rejected: no free DPL slots");
            return send_reply(fd, id, sequence, 0, 0xffffu);
        }
        JDD_LOGI("GET_HANDLE granted handle=%u for donor IPv6 IMS link-local request",
                 handle->id);
        return send_reply(fd, id, sequence, handle->id, JDD_STATUS_OK);
    }

    if ((id == JDD_START_SERVICE || id == JDD_STOP_SERVICE ||
         id == JDD_RELEASE_HANDLE) && body_size == JDD_FIXED_BODY &&
        empty_fixed_tail(body)) {
        request_handle = get32(body);
        handle = find_handle(handles, request_handle);
        if (!handle) {
            JDD_LOGE("DPL request id=%u rejected: unknown handle=%u", id, request_handle);
            return send_reply(fd, id, sequence, request_handle, JDD_STATUS_FAILED);
        }
        if (id == JDD_START_SERVICE) {
            if (!handle->started) {
                if (jd_datad_acquire(&handle->link)) {
                    JDD_LOGI("START_SERVICE failed handle=%u: modem link-local unavailable",
                             request_handle);
                    return send_reply(fd, id, sequence, request_handle,
                                      JDD_STATUS_FAILED);
                }
                handle->started = 1;
            }
            if (send_reply(fd, id, sequence, request_handle, JDD_STATUS_OK))
                return -1;
            if (send_event(fd, request_handle, JDD_EVENT_ENETISCONN, &handle->link)) {
                JDD_LOGE("connected event failed handle=%u; dropping DPL lease", request_handle);
                (void)stop_handle(handle);
                return -1;
            }
            JDD_LOGI("START_SERVICE connected handle=%u interface=%s", request_handle,
                     handle->link.ifname);
            return 0;
        }
        if (id == JDD_STOP_SERVICE) {
            int was_started = handle->started;
            if (stop_handle(handle)) {
                JDD_LOGE("STOP_SERVICE failed handle=%u: shared owner retained lease", request_handle);
                return send_reply(fd, id, sequence, request_handle,
                                  JDD_STATUS_FAILED);
            }
            if (send_reply(fd, id, sequence, request_handle, JDD_STATUS_OK)) return -1;
            if (was_started && send_event(fd, request_handle, JDD_EVENT_ENETCLOSED, NULL))
                return -1;
            JDD_LOGI("STOP_SERVICE completed handle=%u", request_handle);
            return 0;
        }
        {
            int was_started = handle->started;
            if (stop_handle(handle)) {
                JDD_LOGE("RELEASE_HANDLE failed handle=%u: shared owner retained lease", request_handle);
                return send_reply(fd, id, sequence, request_handle,
                                  JDD_STATUS_FAILED);
            }
            handle->used = 0;
            if (send_reply(fd, id, sequence, request_handle, JDD_STATUS_OK)) return -1;
            if (was_started && send_event(fd, request_handle, JDD_EVENT_ENETCLOSED, NULL))
                return -1;
            JDD_LOGI("RELEASE_HANDLE completed handle=%u", request_handle);
            return 0;
        }
    }

    if (id == JDD_START_SERVICE || id == JDD_STOP_SERVICE ||
        id == JDD_RELEASE_HANDLE) {
        JDD_LOGE("DPL request id=%u rejected: body length=%u or reserved fields invalid",
                 id, body_size);
        return -1;
    }
    /* ID6 DNS remains outside this link/lease adapter. */
    JDD_LOGE("DPL request id=%u rejected: operation is not mapped", id);
    return -1;
}

static void cleanup_handles(struct jdd_handle *handles)
{
    unsigned i;
    for (i = 0; i < JDD_MAX_HANDLES; ++i) {
        if (handles[i].used && handles[i].started) {
            JDD_LOGI("DPL client disconnected; releasing handle=%u", handles[i].id);
            (void)stop_handle(&handles[i]);
        }
        memset(&handles[i], 0, sizeof(handles[i]));
    }
}

static void *datad_thread(void *unused)
{
    (void)unused;
    if (service_enabled &&
        property_set("sys.jason.ims.datad.ready", "1"))
        JDD_LOGE("could not publish DPL listener readiness");
    for (;;) {
        int fd = accept(listener_fd, NULL, NULL);
        if (fd < 0) {
            if (errno == EINTR) continue;
            JDD_LOGE("accept failed errno=%d", errno);
            sleep(1);
            continue;
        }
        JDD_LOGI("DPL local client connected enabled=%u", service_enabled);
        {
            struct jdd_handle handles[JDD_MAX_HANDLES];
            memset(handles, 0, sizeof(handles));
            for (;;) {
                unsigned char header[JDD_HEADER_SIZE];
                unsigned char body[JDD_MAX_BODY];
                unsigned char trailing;
                unsigned id, sequence, body_size;
                int rc;
                if (read_all(fd, header, sizeof(header))) break;
                id = get32(header);
                sequence = get32(header + 4);
                body_size = get32(header + 8);
                if (id == JDD_MODEM_LINK_LOCAL) {
                    /* The donor sends just the 12-byte header for this request. */
                    if (body_size || send_modem_link_local(fd, sequence)) break;
                    continue;
                }
                if (id == JDD_GET_HANDLE) {
                    if (body_size != JDD_GET_HANDLE_BODY) {
                        JDD_LOGE("GET_HANDLE rejected: body length=%u", body_size);
                        break;
                    }
                } else if (id == JDD_START_SERVICE || id == JDD_STOP_SERVICE ||
                           id == JDD_RELEASE_HANDLE) {
                    if (body_size != JDD_FIXED_BODY) {
                        JDD_LOGE("request id=%u rejected: body length=%u expected=%u",
                                 id, body_size, JDD_FIXED_BODY);
                        break;
                    }
                } else {
                    JDD_LOGE("request id=%u rejected: unsupported operation", id);
                    break;
                }
                if (body_size > sizeof(body) || read_all(fd, body, body_size) ||
                    read_all(fd, &trailing, sizeof(trailing))) break;
                rc = handle_request(fd, id, sequence, body_size, body, handles);
                if (rc) break;
            }
            cleanup_handles(handles);
        }
        close(fd);
        JDD_LOGI("DPL local client disconnected");
    }
    return NULL;
}

int jason_datad_start(unsigned enabled)
{
    const char *value = getenv("ANDROID_SOCKET_ims_datad");
    char *end;
    long fd;
    pthread_t thread;
    int rc;
    if (!value || !*value) { errno = ENOENT; return -1; }
    errno = 0;
    fd = strtol(value, &end, 10);
    if (errno || *end || fd < 0 || fd > 0x7fffffffL) { errno = EINVAL; return -1; }
    if (started) return 0;
    if (listen((int)fd, 4)) {
        int saved_errno = errno;
        JDD_LOGE("listen on init ims_datad socket failed errno=%d", saved_errno);
        close((int)fd);
        errno = saved_errno;
        return -1;
    }
    listener_fd = (int)fd;
    service_enabled = !!enabled;
    rc = pthread_create(&thread, NULL, datad_thread, NULL);
    if (rc) {
        close(listener_fd);
        listener_fd = -1;
        service_enabled = 0;
        errno = rc;
        return -1;
    }
    started = 1;
    pthread_detach(thread);
    JDD_LOGI("DPL listener active enabled=%u; modem-local IPv6 requests use a separate WDS client",
             service_enabled);
    return 0;
}

void jason_datad_notify_service(unsigned event, unsigned success)
{
    /* DCM owns its own response path; DPL emits per-handle socket events. */
    (void)event;
    (void)success;
}
