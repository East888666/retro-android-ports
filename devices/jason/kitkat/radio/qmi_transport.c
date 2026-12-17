#include "qmi.h"
#include <errno.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <cutils/properties.h>

struct jq_addr {
    unsigned short family;
    struct { unsigned char type; union {
        struct { uint32_t node, port; } id;
    } value; } address;
    unsigned char reserved;
};
typedef char jq_size[sizeof(struct jq_addr) == 20 ? 1 : -1];
typedef char jq_offset[offsetof(struct jq_addr, address.value) == 8 ? 1 : -1];

static int64_t now_ms(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return -1;
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int property_is(const char *name, const char *expected)
{
    char value[PROPERTY_VALUE_MAX];
    property_get(name, value, ""); return !strcmp(value, expected);
}

const char *jq_failure_name(enum jq_failure failure)
{
    switch (failure) {
    case JQ_FAILURE_NONE: return "none";
    case JQ_FAILURE_ARGUMENT: return "argument";
    case JQ_FAILURE_NOT_READY: return "not_ready";
    case JQ_FAILURE_REGISTRY_OPEN: return "registry_open";
    case JQ_FAILURE_REGISTRY_FORMAT: return "registry_format";
    case JQ_FAILURE_SERVICE_MISSING: return "service_missing";
    case JQ_FAILURE_SERVICE_DUPLICATE: return "service_duplicate";
    case JQ_FAILURE_SOCKET: return "socket";
    case JQ_FAILURE_SEND: return "send";
    case JQ_FAILURE_CLOCK: return "clock";
    case JQ_FAILURE_POLL: return "poll";
    case JQ_FAILURE_RECEIVE: return "receive";
    case JQ_FAILURE_RESPONSE_TIMEOUT: return "response_timeout";
    case JQ_FAILURE_INDICATION_TIMEOUT: return "indication_timeout";
    case JQ_FAILURE_INDICATION_INVALID: return "indication_invalid";
    }
    return "unknown";
}

int jq_link_open(unsigned service, struct jq_link *link)
{
    char line[256];
    FILE *registry;
    unsigned matches = 0, node_id = 0, port_id = 0;
    if (!link) return -1;
    link->failure = JQ_FAILURE_NONE; link->system_error = 0;
    if ((service != 1 && service != 2 && service != 3 && service != 5 && service != 9 &&
         service != 11 && service != 0x12 && service != 0x1a && service != 0x24 &&
         service != 0x2f && service != 0x21 && service != 0x2b)) {
        link->failure = JQ_FAILURE_ARGUMENT; return -1;
    }
    if (!property_is("sys.jason.ipc.ready", "1") ||
        !property_is("sys.jason.periph.state", "voted") ||
        !property_is("vendor.peripheral.modem.state", "ONLINE")) {
        link->failure = JQ_FAILURE_NOT_READY; return -1;
    }
    registry = fopen("/sys/kernel/debug/msm_ipc_router/dump_servers", "r");
    if (!registry) {
        link->failure = JQ_FAILURE_REGISTRY_OPEN; link->system_error = errno; return -1;
    }
    while (fgets(line, sizeof(line), registry)) {
        unsigned found, instance, node, port;
        int end = 0;
        if (!strchr(line, '\n')) {
            link->failure = JQ_FAILURE_REGISTRY_FORMAT; goto bad_registry;
        }
        if (!strncmp(line, "Service", 7) || !strncmp(line, "-------", 7)) continue;
        if (sscanf(line, "%x |%x |%x |%x | %n", &found, &instance, &node, &port, &end) != 4 ||
            !end || line[end]) {
            link->failure = JQ_FAILURE_REGISTRY_FORMAT; goto bad_registry;
        }
        /* VOICE is v2 on this phone; WDS/DMS/NAS/WMS/UIM/IMSS/IMSA/PDC are v1. */
        if (found == service && instance == (service == 9 ? 2u : 1u) && node == 0 && port) {
            if (++matches != 1) {
                link->failure = JQ_FAILURE_SERVICE_DUPLICATE; goto bad_registry;
            }
            node_id = node; port_id = port;
        }
    }
    if (ferror(registry)) {
        link->failure = JQ_FAILURE_REGISTRY_FORMAT; link->system_error = errno; goto bad_registry;
    }
    if (matches != 1) {
        link->failure = matches ? JQ_FAILURE_SERVICE_DUPLICATE : JQ_FAILURE_SERVICE_MISSING;
        goto bad_registry;
    }
    fclose(registry);
    link->fd = socket(27, SOCK_DGRAM, 0);
    if (link->fd < 0) {
        link->failure = JQ_FAILURE_SOCKET; link->system_error = errno; return -1;
    }
    link->node = node_id; link->port = port_id; link->transaction = 0; link->service = service;
    return 0;
bad_registry:
    fclose(registry); return -1;
}
void jq_link_close(struct jq_link *link)
{ if (link && link->fd >= 0) { close(link->fd); link->fd = -1; } }

static int receive_frame(struct jq_link *link, struct jq_reply *reply)
{
    struct jq_addr sender;
    struct iovec iov = {reply->bytes, sizeof(reply->bytes)};
    struct msghdr msg;
    ssize_t n;
    memset(&msg, 0, sizeof(msg)); memset(&sender, 0, sizeof(sender));
    msg.msg_name = &sender; msg.msg_namelen = sizeof(sender);
    msg.msg_iov = &iov; msg.msg_iovlen = 1;
    n = recvmsg(link->fd, &msg, MSG_DONTWAIT);
    if (n < 0) return errno == EINTR || errno == EAGAIN ? 1 : -1;
    if (n < 7 || (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) ||
        msg.msg_namelen != sizeof(sender) || sender.family != 27 || sender.address.type != 2 ||
        sender.address.value.id.node != link->node || sender.address.value.id.port != link->port) return 1;
    reply->size = (size_t)n; return 0;
}
int jq_link_send_raw(struct jq_link *link, const unsigned char *frame, size_t size)
{
    struct jq_addr target;
    if (!link || link->fd < 0 || !frame || jq_validate_request(frame, size)) {
        if (link) link->failure = JQ_FAILURE_ARGUMENT;
        return -1;
    }
    if (!property_is("sys.jason.ipc.ready", "1") ||
        !property_is("sys.jason.periph.state", "voted") ||
        !property_is("vendor.peripheral.modem.state", "ONLINE")) {
        link->failure = JQ_FAILURE_NOT_READY;
        return -1;
    }
    memset(&target, 0, sizeof(target)); target.family = 27; target.address.type = 2;
    target.address.value.id.node = link->node; target.address.value.id.port = link->port;
    if (sendto(link->fd, frame, size, MSG_DONTWAIT,
               (struct sockaddr *)&target, sizeof(target)) != (ssize_t)size) {
        link->failure = JQ_FAILURE_SEND; link->system_error = errno;
        return -1;
    }
    link->failure = JQ_FAILURE_NONE; link->system_error = 0;
    return 0;
}

/* Call after poll() reports the link readable. 1 means no usable packet. */
int jq_link_receive_raw(struct jq_link *link, struct jq_reply *reply)
{
    int status;
    if (!link || link->fd < 0 || !reply) {
        if (link) link->failure = JQ_FAILURE_ARGUMENT;
        return -1;
    }
    status = receive_frame(link, reply);
    if (status < 0) {
        link->failure = JQ_FAILURE_RECEIVE; link->system_error = errno;
        return -1;
    }
    return status;
}

int jq_link_poll(struct jq_link *link, jq_indication_fn indication, void *opaque)
{
    /* Bound each pump so a noisy peer cannot starve RIL requests. */
    for (unsigned i = 0; i < 32; ++i) {
        struct pollfd pfd = {link->fd, POLLIN, 0};
        struct jq_reply r;
        int status = poll(&pfd, 1, 0);
        if (!status) return 0;
        if (status < 0) { if (errno == EINTR) continue; return -1; }
        if (!(pfd.revents & POLLIN)) return -1;
        status = receive_frame(link, &r);
        if (status < 0) return -1;
        if (!status && !jq_validate_indication(r.bytes, r.size) && indication) indication(&r, opaque);
    }
    return 0;
}
int jq_link_wait_indication(struct jq_link *link, unsigned message, unsigned timeout_ms,
                            jq_indication_match_fn match, void *opaque)
{
    int64_t now, deadline;
    if (!link) return -1;
    link->failure = JQ_FAILURE_NONE; link->system_error = 0;
    if (link->fd < 0 || !match || !timeout_ms || timeout_ms > 10000) {
        link->failure = JQ_FAILURE_ARGUMENT; return -1;
    }
    if (!property_is("sys.jason.ipc.ready", "1") ||
        !property_is("sys.jason.periph.state", "voted") ||
        !property_is("vendor.peripheral.modem.state", "ONLINE")) {
        link->failure = JQ_FAILURE_NOT_READY; return -1;
    }
    now = now_ms();
    if (now < 0) { link->failure = JQ_FAILURE_CLOCK; link->system_error = errno; return -1; }
    deadline = now + timeout_ms;
    for (;;) {
        struct pollfd pfd = {link->fd, POLLIN, 0};
        struct jq_reply reply;
        int status;
        now = now_ms();
        if (now < 0) { link->failure = JQ_FAILURE_CLOCK; link->system_error = errno; return -1; }
        if (now >= deadline) { link->failure = JQ_FAILURE_INDICATION_TIMEOUT; return -1; }
        status = poll(&pfd, 1, (int)(deadline - now));
        if (status < 0 && errno == EINTR) continue;
        if (status <= 0 || !(pfd.revents & POLLIN)) {
            link->failure = status == 0 ? JQ_FAILURE_INDICATION_TIMEOUT : JQ_FAILURE_POLL;
            link->system_error = status < 0 ? errno : 0; return -1;
        }
        status = receive_frame(link, &reply);
        if (status < 0) { link->failure = JQ_FAILURE_RECEIVE; link->system_error = errno; return -1; }
        if (status || jq_validate_indication(reply.bytes, reply.size) ||
            jq_u16(reply.bytes + 3) != message) continue;
        status = match(&reply, opaque);
        if (!status) return 0;
        if (status < 0) { link->failure = JQ_FAILURE_INDICATION_INVALID; return -1; }
    }
}

int jq_link_exchange(struct jq_link *link, unsigned message, const unsigned char *payload,
                     size_t length, struct jq_reply *reply, jq_indication_fn indication, void *opaque)
{
    struct jq_addr target;
    unsigned char request[1024] = {0};
    int64_t deadline, now;
    unsigned transaction;
    if (!link) return -1;
    link->failure = JQ_FAILURE_NONE; link->system_error = 0;
    if (link->fd < 0 || !reply || length > sizeof(request) - 7 || (length && !payload)) {
        link->failure = JQ_FAILURE_ARGUMENT; return -1;
    }
    if (!property_is("sys.jason.ipc.ready", "1") ||
        !property_is("sys.jason.periph.state", "voted") ||
        !property_is("vendor.peripheral.modem.state", "ONLINE")) {
        link->failure = JQ_FAILURE_NOT_READY; return -1;
    }
    reply->size = 0;
    transaction = link->transaction = (link->transaction + 1) & 65535;
    if (!transaction) transaction = link->transaction = 1;
    memset(&target, 0, sizeof(target)); target.family = 27; target.address.type = 2;
    target.address.value.id.node = link->node; target.address.value.id.port = link->port;
    request[1] = transaction; request[2] = transaction >> 8;
    request[3] = message; request[4] = message >> 8;
    request[5] = length; request[6] = length >> 8;
    if (length) memcpy(request + 7, payload, length);
    /* IRSC was verified before opening; nonblocking alone cannot bound
     * the old kernel's missing-IRSC completion. Never retry a send. */
    if (sendto(link->fd, request, length + 7, MSG_DONTWAIT,
               (struct sockaddr *)&target, sizeof(target)) != (ssize_t)(length + 7)) {
        link->failure = JQ_FAILURE_SEND; link->system_error = errno; return -1;
    }
    now = now_ms();
    if (now < 0) { link->failure = JQ_FAILURE_CLOCK; link->system_error = errno; return -1; }
    /* Data START/STOP are asynchronous modem operations, not 3s GETs.
     * Do not retransmit either after an uncertain result. */
    deadline = now + ((link->service == 5 && message == 0x20) ||
                      (link->service == 1 && (message == 0x20 || message == 0x21)) ? 60000 : 3000);
    for (;;) {
        struct pollfd pfd = {link->fd, POLLIN, 0};
        int status;
        now = now_ms();
        if (now < 0) { link->failure = JQ_FAILURE_CLOCK; link->system_error = errno; return -1; }
        if (now >= deadline) { link->failure = JQ_FAILURE_RESPONSE_TIMEOUT; return -1; }
        status = poll(&pfd, 1, (int)(deadline - now));
        if (status < 0 && errno == EINTR) continue;
        if (status <= 0 || !(pfd.revents & POLLIN)) {
            link->failure = status == 0 ? JQ_FAILURE_RESPONSE_TIMEOUT : JQ_FAILURE_POLL;
            link->system_error = status < 0 ? errno : 0; return -1;
        }
        status = receive_frame(link, reply);
        if (status < 0) { link->failure = JQ_FAILURE_RECEIVE; link->system_error = errno; return -1; }
        if (status) continue;
        if (!jq_validate_indication(reply->bytes, reply->size)) {
            if (indication) indication(reply, opaque);
            continue;
        }
        if (!jq_validate_reply(reply->bytes, reply->size, message, transaction)) return 0;
    }
}
int jq_query_result(unsigned service, unsigned message, const unsigned char *payload,
                    size_t length, struct jq_reply *reply)
{
    struct jq_link link = {.fd = -1};
    int rc;
    reply->size = 0;
    if (jq_link_open(service, &link)) return -1;
    rc = jq_link_exchange(&link, message, payload, length, reply, NULL, NULL);
    jq_link_close(&link); return rc;
}
int jq_query(unsigned service, unsigned message, const unsigned char *payload,
             size_t length, struct jq_reply *reply)
{
    const unsigned char *p; size_t n;
    if (jq_query_result(service, message, payload, length, reply)) return -1;
    p = jq_tlv(reply, 2, &n);
    return p && n == 4 && !jq_u16(p) ? 0 : -1;
}

int jq_mode(void)
{
    struct jq_reply reply;
    const unsigned char *p;
    size_t n;
    if (jq_query(2, 0x2d, NULL, 0, &reply)) return -1;
    p = jq_tlv(&reply, 1, &n); return p && n == 1 ? p[0] : -1;
}

int jq_activate(const struct jq_sim *sim)
{
    struct jq_reply reply;
    unsigned char p[48] = {1, 2, 0, 0, 1, 0x10};
    if (sim->primary != 0xffff) return 0;
    if (!sim->slot || sim->slot > 8 || !sim->aid_size || sim->aid_size > 32 ||
        sim->app_state != 1 || sim->app_type != 2) return -1;
    p[6] = 2 + sim->aid_size; p[8] = sim->slot; p[9] = sim->aid_size;
    memcpy(p + 10, sim->aid, sim->aid_size);
    return jq_query(11, 0x38, p, 10 + sim->aid_size, &reply);
}

int jq_set_power(int on)
{
    struct jq_reply reply;
    struct jq_sim sim;
    unsigned char p[] = {1, 1, 0, on ? 0 : 1};
    if (jq_query(2, 0x2e, p, sizeof(p), &reply)) return -1;
    if (!on) return 0;
    if (jq_query(11, 0x2f, NULL, 0, &reply) || jq_sim_parse(&reply, &sim)) return -1;
    if (sim.slot && sim.primary == 0xffff && sim.app_state == 1)
        return jq_activate(&sim);
    return 0;
}
