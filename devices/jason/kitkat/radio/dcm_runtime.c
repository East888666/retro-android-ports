/* Production IMS DCM endpoint. PDP work is delegated to the RIL's shared
 * data owner; this service never starts a second WDS client for an IMS lease. */
#include "dcm.h"
#include "dcm_runtime.h"
#include "data.h"
#include "ims_datad.h"
#include <errno.h>
#include <stdarg.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <stddef.h>
#include <time.h>
#include <unistd.h>
#include <android/log.h>

#define JDC_SERVICE 0x302
#define JDC_INSTANCE 1
#define JDC_MAX_PACKET 1044
#define JDC_DROP_LOG_LIMIT 8
#define JDC_QMI_FAILURE 2
static void dcm_log(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    __android_log_vprint(ANDROID_LOG_INFO, "jason-dcm", format, args);
    va_end(args);
}
#define JDC_LOG(...) dcm_log(__VA_ARGS__)

struct jdc_addr {
    unsigned short family;
    struct { unsigned char type; struct { uint32_t node, port; } value; } address;
    unsigned char reserved;
};
typedef char jdc_addr_size[sizeof(struct jdc_addr) == 20 ? 1 : -1];
typedef char jdc_addr_offset[offsetof(struct jdc_addr, address.value) == 8 ? 1 : -1];

struct jdc_runtime {
    struct jdc_control control;
    unsigned peer_port, leased;
    unsigned pdp_drop_logs, other_drop_logs;
};

static pthread_mutex_t peer_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t peer_changed = PTHREAD_COND_INITIALIZER;
static struct in6_addr peer_address;
static int peer_valid;

static void publish_link_local(const struct jdc_control *control)
{
    pthread_mutex_lock(&peer_lock);
    peer_valid = control && control->peer_valid;
    if (peer_valid) {
        memcpy(&peer_address, control->peer_address, sizeof(peer_address));
        pthread_cond_signal(&peer_changed);
    }
    pthread_mutex_unlock(&peer_lock);
}

int jason_dcm_get_link_local(struct in6_addr *address, unsigned wait_seconds)
{
    struct timespec deadline;
    int rc = -1;

    pthread_mutex_lock(&peer_lock);
    if (!peer_valid && wait_seconds && !clock_gettime(CLOCK_REALTIME, &deadline)) {
        deadline.tv_sec += wait_seconds;
        while (!peer_valid && !pthread_cond_timedwait(&peer_changed, &peer_lock, &deadline)) {}
    }
    if (peer_valid) {
        *address = peer_address;
        rc = 0;
    }
    pthread_mutex_unlock(&peer_lock);
    return rc;
}

static int release_lease(struct jdc_runtime *runtime)
{
    if (!runtime->leased) return 0;
    if (jd_dcm_cleanup()) {
        JDC_LOG("DCM lease cleanup pending; shared data owner has not confirmed release");
        return -1;
    }
    runtime->leased = 0;
    return 0;
}

static int send_packet(int fd, const unsigned char *packet, size_t size,
                       const struct jdc_addr *peer)
{
    return sendto(fd, packet, size, MSG_DONTWAIT,
                  (const struct sockaddr *)peer, sizeof(*peer)) == (ssize_t)size ? 0 : -1;
}

static int handle_request(int fd, const unsigned char *packet, size_t size,
                          const struct jdc_addr *peer,
                          struct jdc_runtime *runtime)
{
    unsigned char reply[128], indication[128];
    struct jdc_event event;
    struct jd_call call;
    size_t reply_size;
    reply_size = jdc_control_response(packet, size, reply, sizeof(reply),
                                      &event, &runtime->control);
    if (!reply_size) return 0;
    runtime->peer_port = peer->address.value.port;
    if (event.activation && event.error == 94) {
        unsigned error = 48;
        int supported = event.ims_apn && event.apn_type == 0 &&
            (event.rat == 1 || event.rat == 2) && event.family == 1 &&
            (event.profile_default || event.profile == 2) &&
            (!event.has_subscription || event.subscription == 0) &&
            (!event.has_slot || event.slot == 0) &&
            (!event.has_instance || event.instance == UINT32_MAX ||
             event.instance == 0);
        int setup_rc = -1;
        int acquired = 0;
        size_t indication_size = 0;
        memset(&call, 0, sizeof(call));
        if (supported) {
            setup_rc = jd_dcm_setup(event.profile_default ? UINT32_MAX : event.profile,
                                    event.family, &call);
            acquired = setup_rc == 0 && !call.ril.status;
            if (acquired && call.ril.cid == 1 &&
                !strcmp(call.type, "IPV6")) {
                error = 0;
                indication_size = jdc_pdp_activate_indication(&event, 0,
                    (unsigned)call.ril.cid, call.addresses, indication,
                    sizeof(indication));
                if (!indication_size) {
                    error = 2;
                    if (!runtime->leased) {
                        runtime->leased = 1;
                        if (release_lease(runtime)) return -1;
                    }
                    acquired = 0;
                }
            } else {
                error = 2;
                if (acquired && !runtime->leased) {
                    runtime->leased = 1;
                    if (release_lease(runtime)) return -1;
                    acquired = 0;
                }
            }
        }
        reply_size = jdc_pdp_activate_reply(packet, size, &event, error,
                                             reply, sizeof(reply));
        if (!reply_size) {
            if (acquired && !runtime->leased) {
                runtime->leased = 1;
                if (release_lease(runtime)) return -1;
            }
            return 0;
        }
        if (send_packet(fd, reply, reply_size, peer)) {
            if (acquired && !runtime->leased) {
                runtime->leased = 1; (void)release_lease(runtime);
            }
            return -1;
        }
        if (!error && send_packet(fd, indication, indication_size, peer)) {
            if (acquired && !runtime->leased) {
                runtime->leased = 1; (void)release_lease(runtime);
            }
            return -1;
        }
        if (!error) runtime->leased = 1;
        jason_datad_notify_service(JASON_DATAD_START_EVENT, !error);
        if (error)
            JDC_LOG("PDP_ACTIVATE rejected backend request error=%u supported=%u; no success indication",
                    error, supported);
        else
            JDC_LOG("PDP_ACTIVATE leased IMS CID=%u family=IPv6; actual address indication sent",
                    (unsigned)call.ril.cid);
        return 0;
    }
    if (event.message == 0x21 && event.error == 94) {
        unsigned error = 2;
        if (runtime->leased && event.has_pdp_id && event.pdp_id == 1 &&
            (!event.has_instance || event.instance == UINT32_MAX ||
             event.instance == 0) && !jd_dcm_deactivate(event.pdp_id)) {
            runtime->leased = 0; error = 0;
        }
        reply_size = jdc_pdp_deactivate_reply(packet, size, &event, error,
                                               reply, sizeof(reply));
        if (!reply_size) return 0;
        if (send_packet(fd, reply, reply_size, peer)) return -1;
        if (!error) jason_datad_notify_service(JASON_DATAD_STOP_EVENT, 1);
        JDC_LOG("PDP_DEACTIVATE cid=%u result=%s", event.pdp_id,
                error ? "rejected" : "released-or-retained-by-shared-lease");
        return 0;
    }
    if (send_packet(fd, reply, reply_size, peer)) return -1;
    if (event.link_recorded) publish_link_local(&runtime->control);
    if (event.message == 0x20 || event.message == 0x21)
        JDC_LOG("PDP request message=0x%02x explicitly rejected error=%u; DSI lifecycle not enabled",
                event.message, event.error);
    else if (event.error)
        JDC_LOG("request message=0x%02x rejected error=%u", event.message, event.error);
    else if (event.link_address)
        JDC_LOG("link endpoint metadata accepted family=%u bytes=%u port_present=%u peer_recorded=%u; AP address unchanged",
                event.link_family, event.link_bytes, event.link_port_present,
                event.link_recorded);
    else if (event.has_service_mask)
        JDC_LOG("service status received CM=%u UCE=%u; modem state unchanged",
                !!(event.service_mask & 1), !!(event.service_mask & 2));
    if (event.bt_failure_report) {
        size_t indication = jdc_bt_failure(&runtime->control, reply, sizeof(reply));
        if (!indication || send_packet(fd, reply, indication, peer)) return -1;
        JDC_LOG("Bluetooth subscription acknowledged; BT_FAILURE=2 reported (provider unavailable)");
    }
    return 0;
}

static int handle_datagram(int fd, const unsigned char *packet, size_t size,
                           const struct jdc_addr *peer, const struct msghdr *msg,
                           struct jdc_runtime *runtime)
{
    /* The message ID is a header candidate until the envelope is validated. */
    unsigned message = size >= 7 ? jq_u16(packet + 3) : 0;
    int pdp = message == 0x20 || message == 0x21;
    const char *reason = NULL;
    if (size > JDC_MAX_PACKET || (msg->msg_flags & (MSG_TRUNC | MSG_CTRUNC)))
        reason = "truncated";
    else if (msg->msg_namelen != sizeof(*peer) || peer->family != 27 ||
             peer->address.type != 2 || peer->address.value.node != 0 ||
             !peer->address.value.port)
        reason = "sender";
    else if (jq_validate_request(packet, size))
        reason = "qmi-envelope";
    else if (runtime->peer_port && runtime->peer_port != peer->address.value.port)
        reason = "pinned-peer";

    if (reason) {
        unsigned *logged = pdp ? &runtime->pdp_drop_logs : &runtime->other_drop_logs;
        if (*logged < JDC_DROP_LOG_LIMIT) {
            ++*logged;
            JDC_LOG("DCM receive drop reason=%s header_id=0x%04x bytes=%zu%s",
                    reason, message, size,
                    *logged == JDC_DROP_LOG_LIMIT ? "; drop log limit reached" : "");
        }
        return 0;
    }
    if (pdp)
        JDC_LOG("DCM PDP request accepted at ingress message=0x%04x", message);
    return handle_request(fd, packet, size, peer, runtime);
}

static int bind_service(void)
{
    struct jdc_addr address;
    int fd = socket(27, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    memset(&address, 0, sizeof(address)); address.family = 27;
    address.address.type = 1; address.address.value.node = JDC_SERVICE;
    address.address.value.port = JDC_INSTANCE;
    if (bind(fd, (struct sockaddr *)&address, sizeof(address))) { close(fd); return -1; }
    return fd;
}

static void *dcm_thread(void *unused)
{
    struct jdc_runtime runtime;
    (void)unused;
    memset(&runtime, 0, sizeof(runtime));
    for (;;) {
        if (release_lease(&runtime)) { sleep(5); continue; }
        memset(&runtime, 0, sizeof(runtime));
        int fd = bind_service();
        if (fd < 0) {
            JDC_LOG("service bind pending errno=%d", errno);
            sleep(5); continue;
        }
        JDC_LOG("production DCM service 0x302 instance 1 registered; receive diagnostics enabled");
        for (;;) {
            unsigned char packet[JDC_MAX_PACKET]; struct jdc_addr peer;
            struct iovec iov = {packet, sizeof(packet)}; struct msghdr msg;
            memset(&peer, 0, sizeof(peer)); memset(&msg, 0, sizeof(msg));
            msg.msg_name = &peer; msg.msg_namelen = sizeof(peer);
            msg.msg_iov = &iov; msg.msg_iovlen = 1;
            ssize_t n = recvmsg(fd, &msg, 0);
            if (n < 0) { if (errno == EINTR) continue; break; }
            if (handle_datagram(fd, packet, (size_t)n, &peer, &msg, &runtime)) {
                JDC_LOG("request reply failed errno=%d", errno); break;
            }
        }
        publish_link_local(NULL);
        close(fd);
        (void)release_lease(&runtime);
        JDC_LOG("service socket closed; retrying registration");
        sleep(1);
    }
    return NULL;
}

int jason_dcm_start(void)
{
    pthread_t thread;
    int rc = pthread_create(&thread, NULL, dcm_thread, NULL);
    if (rc) { errno = rc; return -1; }
    pthread_detach(thread); return 0;
}
