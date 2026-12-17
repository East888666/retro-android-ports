/* Exercise the production dispatcher with no sockets, modem or RF changes. */
#include <assert.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <sys/socket.h>
static ssize_t fake_sendto(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
#define sendto fake_sendto
#include "dcm_runtime.c"
#undef sendto
static unsigned setups, cleanups, deactivations, sends, fail_send, bad_address, setup_error;
static unsigned last_error;
static char last_log[192];
int __android_log_vprint(int priority, const char *tag, const char *fmt, va_list args)
{
    (void)priority; (void)tag;
    return vsnprintf(last_log, sizeof(last_log), fmt, args);
}
int jd_dcm_setup(unsigned profile, unsigned family, struct jd_call *call)
{
    assert((profile == 2 || profile == UINT32_MAX) && family == 1);
    ++setups; memset(call, 0, sizeof(*call)); call->ril.status = setup_error;
    call->ril.cid = 1; strcpy(call->type, "IPV6");
    strcpy(call->addresses, bad_address ? "invalid/128" : "2001:db8::1/128");
    return 0;
}
int jd_dcm_cleanup(void) { ++cleanups; return 0; }
void jason_datad_notify_service(unsigned event, unsigned success)
{
    (void)event; (void)success;
}
int jd_dcm_deactivate(unsigned cid) { assert(cid == 1); ++deactivations; return 0; }
static ssize_t fake_sendto(int fd, const void *packet, size_t size, int flags,
                           const struct sockaddr *peer, socklen_t peer_size)
{
    const unsigned char *p = packet;
    (void)fd; (void)flags; (void)peer; (void)peer_size;
    ++sends;
    if (sends == fail_send) return -1;
    if (p[0] == 2) { assert(!jq_validate_reply(p, size, jq_u16(p+3), 1)); last_error = jq_u16(p+12); }
    else assert(!jq_validate_indication(p, size));
    return size;
}
static size_t activation(unsigned char *p, unsigned instance)
{
    memset(p, 0, 40); p[1] = 1; p[3] = 0x20; p[5] = 30;
    p[7] = 1; p[8] = 20; p[10] = 3; memcpy(p+11, "ims", 3);
    p[18] = 1; p[22] = 1; p[26] = 2;
    p[30] = 0x13; p[31] = 4; p[33] = instance;
    return 37;
}
int main(void)
{
    struct jdc_runtime runtime = {0};
    struct jdc_addr peer = {0};
    struct msghdr msg = {.msg_namelen = sizeof(peer)};
    unsigned char packet[40];
    peer.family = 27;
    peer.address.type = 2;
    peer.address.value.port = 10;
    size_t n = activation(packet, 1);
    msg.msg_flags = MSG_TRUNC;
    assert(!handle_datagram(0, packet, n, &peer, &msg, &runtime));
    assert(strstr(last_log, "reason=truncated header_id=0x0020"));
    msg.msg_flags = 0;
    peer.address.value.node = 1;
    assert(!handle_datagram(0, packet, n, &peer, &msg, &runtime));
    assert(strstr(last_log, "reason=sender header_id=0x0020"));
    peer.address.value.node = 0;
    assert(!handle_datagram(0, packet, n - 1, &peer, &msg, &runtime));
    assert(strstr(last_log, "reason=qmi-envelope header_id=0x0020"));
    for (unsigned i = 0; i < JDC_DROP_LOG_LIMIT + 1; ++i)
        assert(!handle_datagram(0, packet, 0, &peer, &msg, &runtime));
    assert(runtime.other_drop_logs == JDC_DROP_LOG_LIMIT);
    assert(runtime.pdp_drop_logs == 3 && !sends && !setups && !runtime.peer_port);
    assert(!handle_datagram(0, packet, n, &peer, &msg, &runtime));
    assert(!setups && last_error == 48 && !runtime.leased);
    activation(packet, 0);
    assert(!handle_datagram(0, packet, n, &peer, &msg, &runtime));
    assert(setups == 1 && !last_error && runtime.leased && sends == 3);
    bad_address = 1;
    assert(!handle_datagram(0, packet, n, &peer, &msg, &runtime));
    assert(last_error == 2 && runtime.leased && !cleanups);
    bad_address = 0; setup_error = 1;
    assert(!handle_datagram(0, packet, n, &peer, &msg, &runtime));
    assert(last_error == 2 && runtime.leased && !cleanups);
    setup_error = 0;
    peer.address.value.port = 11;
    unsigned before = sends;
    assert(!handle_datagram(0, packet, n, &peer, &msg, &runtime) && sends == before);
    assert(strstr(last_log, "reason=pinned-peer header_id=0x0020"));
    peer.address.value.port = 10;
    memset(packet, 0, sizeof(packet)); packet[1]=1; packet[3]=0x21;
    packet[5]=4; packet[7]=1; packet[8]=1; packet[10]=1;
    assert(!handle_datagram(0, packet, 11, &peer, &msg, &runtime));
    assert(!last_error && !runtime.leased && deactivations == 1);
    activation(packet, 0); bad_address = 1;
    assert(!handle_datagram(0, packet, n, &peer, &msg, &runtime));
    assert(last_error == 2 && !runtime.leased && cleanups == 1);
    bad_address = 0; fail_send = sends + 2;
    assert(handle_datagram(0, packet, n, &peer, &msg, &runtime) == -1);
    assert(!runtime.leased && cleanups == 2);
    fail_send = 0;
    assert(!handle_datagram(0, packet, n, &peer, &msg, &runtime) && runtime.leased);
    assert(!release_lease(&runtime) && !runtime.leased && cleanups == 3);
    assert(!release_lease(&runtime) && cleanups == 3);
    struct in6_addr address, expected;
    assert(jason_dcm_get_link_local(&address, 0) == -1);
    memset(packet, 0, sizeof(packet));
    packet[1] = 1; packet[3] = 0x23; packet[5] = 17;
    packet[7] = 1; packet[8] = 14;
    packet[10] = 1; /* UDP port */
    packet[12] = 1; /* IPv6 family */
    packet[16] = 7;
    memcpy(packet + 17, "fe80::1", 7);
    fail_send = sends + 1;
    assert(handle_datagram(0, packet, 24, &peer, &msg, &runtime) == -1);
    assert(jason_dcm_get_link_local(&address, 0) == -1);
    fail_send = 0;
    assert(!handle_datagram(0, packet, 24, &peer, &msg, &runtime));
    assert(last_error == 0 && jason_dcm_get_link_local(&address, 0) == 0);
    assert(inet_pton(AF_INET6, "fe80::1", &expected) == 1);
    assert(!memcmp(&address, &expected, sizeof(expected)));
    publish_link_local(NULL);
    assert(jason_dcm_get_link_local(&address, 0) == -1);
    puts("PASS DCM runtime: bounded receive diagnostics, pinned peer, validated link-local cache, activation/address delivery, duplicate failure preserves lease, socket cleanup");
    return 0;
}
