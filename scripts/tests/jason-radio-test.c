/* Run the actual read-only QMI transport with mocked kernel/property I/O. */
#include <poll.h>
static int fixture_poll(struct pollfd *, nfds_t, int);
#define socket fixture_socket
#define sendto fixture_sendto
#define recvmsg fixture_recvmsg
#define poll fixture_poll
#define close fixture_close
#define fopen fixture_fopen
#define clock_gettime fixture_clock_gettime
#define geteuid fixture_geteuid
#define main probe_main
#include "radio_probe.c"
#undef main
#undef fopen
#include <assert.h>
#include <stdarg.h>

static unsigned char packet[128];
static size_t packet_size;
static int gate = 1, online = 1, storage = 1, root = 1;
static int sends, sockets, closes, publications, fail_send, fail_publish;
static int bad_sender, truncated, elapsed, timeout;
static const char *registry = "Service    |Instance   |Node_id    |Port_id    |\n"
    "------------------------------------------------------------\n"
    "0x00000002 |0x00000001 |0x00000000 |0x00000054 |\n";
static const char expected_revision[] = "953_GEN_PACK-test.1";

int __android_log_print(int priority, const char *tag, const char *format, ...)
{ (void)priority; (void)tag; (void)format; return 0; }
uid_t fixture_geteuid(void) { return root ? 0 : 1000; }
int jason_ipc_storage_ready(void) { return !storage; }
int property_get(const char *key, char *value, const char *fallback)
{
    const char *text;
    (void)fallback;
    if (!strcmp(key, "sys.jason.ipc.ready")) text = gate ? "1" : "";
    else if (!strcmp(key, "sys.jason.periph.state")) text = gate ? "voted" : "preparing";
    else { assert(!strcmp(key, "vendor.peripheral.modem.state")); text = online ? "ONLINE" : "OFFLINE"; }
    strcpy(value, text);
    return strlen(value);
}
int property_set(const char *key, const char *value)
{
    assert(!strcmp(key, "gsm.version.baseband"));
    assert(!strcmp(value, expected_revision));
    ++publications;
    return fail_publish ? -1 : 0;
}
FILE *fixture_fopen(const char *path, const char *mode)
{
    FILE *f;
    assert(!strcmp(path, "/sys/kernel/debug/msm_ipc_router/dump_servers"));
    assert(!strcmp(mode, "r"));
    f = tmpfile(); assert(f); fputs(registry, f); rewind(f); return f;
}
int fixture_socket(int family, int type, int protocol)
{ assert(family == 27 && type == SOCK_DGRAM && protocol == 0); ++sockets; return 42; }
ssize_t fixture_sendto(int fd, const void *data, size_t length, int flags,
                       const struct sockaddr *target, socklen_t target_size)
{
    const unsigned char wire[] = {0, 1, 0, 0x23, 0, 0, 0};
    const unsigned char address[] = {27, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0,
                                     0x54, 0, 0, 0, 0, 0, 0, 0};
    assert(fd == 42 && flags == MSG_DONTWAIT && length == sizeof(wire));
    assert(!memcmp(data, wire, sizeof(wire)));
    assert(target_size == sizeof(address) && !memcmp(target, address, sizeof(address)));
    ++sends;
    return fail_send ? -1 : (ssize_t)length;
}
ssize_t fixture_recvmsg(int fd, struct msghdr *msg, int flags)
{
    struct jason_ipc_sockaddr from;
    assert(fd == 42 && flags == MSG_DONTWAIT && msg->msg_iovlen == 1);
    assert(msg->msg_iov[0].iov_len >= packet_size);
    memset(&from, 0, sizeof(from));
    from.family = 27; from.address.type = 2;
    from.address.value.id.port = bad_sender ? 0x55 : 0x54;
    memcpy(msg->msg_name, &from, sizeof(from));
    msg->msg_namelen = sizeof(from);
    msg->msg_flags = truncated ? MSG_TRUNC : 0;
    memcpy(msg->msg_iov[0].iov_base, packet, packet_size);
    return packet_size;
}
int fixture_poll(struct pollfd *fds, nfds_t count, int milliseconds)
{ assert(count == 1 && fds[0].fd == 42 && milliseconds > 0); fds[0].revents = POLLIN; return timeout ? 0 : 1; }
int fixture_close(int fd) { assert(fd == 42); ++closes; return 0; }
int fixture_clock_gettime(clockid_t id, struct timespec *now)
{ assert(id == CLOCK_MONOTONIC); now->tv_sec = elapsed++; now->tv_nsec = 0; return 0; }

static void response(void)
{
    size_t length = strlen(expected_revision);
    const unsigned char first[] = {2, 1, 0, 0x23, 0, 0, 0, 2, 4, 0, 0, 0, 0, 0, 1, 0, 0};
    memcpy(packet, first, sizeof(first));
    packet[15] = length;
    memcpy(packet + sizeof(first), expected_revision, length);
    packet_size = sizeof(first) + length;
    packet[5] = packet_size - 7;
    elapsed = 0;
}
int main(void)
{
    char revision[PROPERTY_VALUE_MAX], tiny[2];
    char *normal[] = {"jason-radio-probe"};
    char *publish[] = {"jason-radio-probe", "--publish-baseband"};
    unsigned char original[128];
    size_t i, length;
    response(); length = packet_size; memcpy(original, packet, packet_size);
    assert(!jason_qmi_revision(packet, packet_size, 1, revision, sizeof(revision)));
    assert(!strcmp(revision, expected_revision));
    for (i = 0; i < length; i++)
        assert(jason_qmi_revision(packet, i, 1, revision, sizeof(revision)));
    assert(jason_qmi_revision(packet, length, 2, revision, sizeof(revision)));
    assert(jason_qmi_revision(packet, length, 1, tiny, sizeof(tiny)));
    packet[0] = 4;
    assert(jason_qmi_revision(packet, length, 1, revision, sizeof(revision)));
    memcpy(packet, original, length); packet[10] = 1;
    assert(jason_qmi_revision(packet, length, 1, revision, sizeof(revision)));
    memcpy(packet, original, length); packet[17] = '\n';
    assert(jason_qmi_revision(packet, length, 1, revision, sizeof(revision)));
    response();
    gate = 0; assert(query(revision, sizeof(revision)) && !sockets && !sends);
    gate = 1; online = 0; assert(query(revision, sizeof(revision)) && !sockets);
    online = 1; storage = 0; assert(query(revision, sizeof(revision)) && !sockets);
    storage = 1; root = 0; assert(query(revision, sizeof(revision)) && !sockets);
    root = 1;
    assert(!probe_main(1, normal) && !publications && sends == 1 && closes == 1);
    response(); assert(!probe_main(2, publish) && publications == 1);
    response(); bad_sender = 1; assert(probe_main(2, publish) == 1 && publications == 1);
    response(); bad_sender = 0; truncated = 1; assert(probe_main(2, publish) == 1 && publications == 1);
    response(); truncated = 0; timeout = 1; assert(probe_main(2, publish) == 1 && publications == 1);
    response(); timeout = 0; fail_send = 1; assert(probe_main(2, publish) == 1 && publications == 1);
    response(); fail_send = 0; fail_publish = 1; assert(probe_main(2, publish) == 1 && publications == 2);
    assert(sockets == closes);
    registry = "0x00000002 |0x00000001 |0x00000001 |0x00000054 |\n";
    response(); assert(probe_main(2, publish) == 1 && publications == 2);
    registry = "0x00000002 |0x00000001 |0x00000000 |0x00000054 |\n"
               "0x00000002 |0x00000001 |0x00000000 |0x00000055 |\n";
    response(); assert(probe_main(2, publish) == 1 && publications == 2);
    puts("PASS real QMI transport: readiness, exact 20-byte address/7-byte read-only request, sender/framing/result validation, timeout, cleanup and explicit-only publication");
    return 0;
}
