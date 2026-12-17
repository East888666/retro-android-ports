/* Exercise the actual WDS implementation, with no socket/device access. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../devices/jason/kitkat/radio/wds.c"
static unsigned opens, closes, starts, stops, fail_message;
static int transport_fail, qmi_fail, malformed, missing, no_ims, ambiguous, wrong_binding;
static int disabled, bad_pdp, profile_truncated, duplicate, wrong_type;
static unsigned missing_handle, bad_handle, start_family, bad_ipv6_gateway_prefix;
static unsigned default_apn, modem_link_local, runtime_bad_tag, packet_status = 2;
static void tlv(struct jq_reply *r, unsigned tag, const unsigned char *p, size_t n)
{
    assert(r->size + n + 3 <= sizeof(r->bytes));
    r->bytes[r->size++] = tag; r->bytes[r->size++] = n; r->bytes[r->size++] = n >> 8;
    memcpy(r->bytes + r->size, p, n); r->size += n;
}
int jq_link_open(unsigned service, struct jq_link *link)
{ assert(service == 1); link->fd = 80 + ++opens; return 0; }
void jq_link_close(struct jq_link *link)
{ if (link->fd >= 0) ++closes; link->fd = -1; }
int jq_link_exchange(struct jq_link *link, unsigned message, const unsigned char *data,
                     size_t size, struct jq_reply *r, jq_indication_fn cb, void *arg)
{
    const unsigned char ok[] = {0,0,0,0}, bad[] = {1,0,26,0};
    const unsigned char primary[] = {1,4,0,1,0,0,0};
    assert(link->fd >= 81 && !cb && !arg);
    memset(r, 0, sizeof(*r)); r->size = 7;
    if (message == fail_message && transport_fail) return -1;
    tlv(r, 2, message == fail_message && qmi_fail ? bad : ok, 4);
    switch (message) {
    case 0xaf: assert(size == sizeof(primary) && !memcmp(data, primary, size)); break;
    case 0xb0: {
        unsigned char b[] = {wrong_binding ? 0 : 1,0,0,0};
        assert(!size && !data); tlv(r, 0x10, b, 4); break;
    }
    case 0x2a: {
        const unsigned char request[] = {0x10,1,0,0};
        unsigned char list[] = {2,0,1,1,'a',0,2,3,'i','m','s'};
        assert(!modem_link_local && size == sizeof(request) && !memcmp(data, request, size));
        if (duplicate) list[6] = 1;
        if (wrong_type) list[5] = 1;
        tlv(r, 1, list, sizeof(list) - (profile_truncated ? 1 : 0)); break;
    }
    case 0x2b: {
        unsigned char pdp = bad_pdp ? 0 : 3, off = disabled ? 1 : 0, on = 1, zero = 0;
        unsigned char mask[] = {2,0,0,0,0,0,0,0};
        assert(!modem_link_local && size == 5 && data[0] == 1 && data[1] == 2 && !data[2] && !data[3]);
        if (missing) break;
        tlv(r, 0x11, &pdp, 1); tlv(r, 0x2f, &off, 1);
        tlv(r, 0x1f, &on, 1); tlv(r, 0x21, &zero, 1); tlv(r, 0x22, &zero, 1);
        if (malformed) tlv(r, 0xdd, mask, 7); else tlv(r, 0xdd, mask, 8);
        if (!no_ims && (data[4] == 2 || ambiguous)) tlv(r, 0x14, (const unsigned char *)"IMS", 3);
        else if (default_apn) tlv(r, 0x14, (const unsigned char *)"cmnet", 5);
        else tlv(r, 0x14, (const unsigned char *)"internet", 8);
        break;
    }
    case 0xa2: {
        const unsigned char expected[] = {0x10,8,0,4,0,0,0,1,0,0,0,0x11,1,0,1};
        assert(size == sizeof(expected) && !memcmp(data,expected,size)); break;
    }
    case 0x20: {
        unsigned char expected[] = {0x19,1,0,0, 0x30,1,0,1, 0x31,1,0,2,
                                     0x35,1,0,1, 0x38,4,0,2,0,0,0};
        unsigned char handle[] = {0x34,0x12,0,0};
        const unsigned char end[] = {14,0}, verbose[] = {3,0,0x41,0};
        ++starts; expected[3] = start_family;
        if (default_apn) { expected[11] = 1; expected[19] = 1; }
        const unsigned char local[] = {0x19,1,0,6, 0x34,2,0,0x88,0x88, 0x35,1,0,1};
        if (modem_link_local) assert(size == sizeof(local) && !memcmp(data, local, size));
        else assert(size == sizeof(expected) && !memcmp(data, expected, size));
        if (qmi_fail && message == fail_message) { tlv(r,0x10,end,2); tlv(r,0x11,verbose,4); }
        else if (!missing_handle) {
            if (bad_handle) memset(handle, 255, sizeof(handle));
            tlv(r,1,handle,4);
        }
        break;
    }
    case 0x2d: {
        const unsigned char expected[] = {0x10,4,0,0x10,0xab,0,0};
        unsigned char ipv6[17] = {0x20,1}, list[17] = {1,0x20,1}, family = 6;
        unsigned char gateway6[17] = {0xfe,0x80};
        const unsigned char mtu[] = {0xdc,5,0,0};
        assert(size == sizeof(expected) && !memcmp(data,expected,size));
        ipv6[15] = 0x5a; list[16] = 0xa5; gateway6[15] = 1;
        ipv6[16] = 64; tlv(r,0x25,ipv6,sizeof(ipv6));tlv(r,0x2e,list,sizeof(list));
        gateway6[16] = bad_ipv6_gateway_prefix ? 129 : 64;
        tlv(r,0x26,gateway6,runtime_bad_tag==0x26?16:17);
        family=start_family;
        const unsigned char address4[]={2,0,0,10},dns4[]={53,2,0,192},gateway4[]={1,0,0,10};
        unsigned char dns6[16]={0x20,1,0xd,0xb8};dns6[15]=0x53;
        tlv(r,0x1e,address4,runtime_bad_tag==0x1e?3:4);
        tlv(r,0x15,dns4,runtime_bad_tag==0x15?3:4);
        tlv(r,0x20,gateway4,runtime_bad_tag==0x20?3:4);
        tlv(r,0x27,dns6,runtime_bad_tag==0x27?15:16);
        tlv(r,0x2b,&family,1);tlv(r,0x29,mtu,4);break;
    }
    case 0x22: {
        unsigned char state=packet_status;
        assert(!data && !size);tlv(r,1,&state,1);break;
    }
    case 0x21: {
        const unsigned char expected[] = {1,4,0,0x34,0x12,0,0};
        assert(size == sizeof(expected) && !memcmp(data, expected, size)); ++stops; break;
    }
    default: assert(!"Unapproved WDS request (no profile/config setter permitted)");
    }
    return 0;
}
int main(void)
{
    struct jw_snapshot snapshot;
    struct jw_error error;
    struct jw_session session = {.link = {.fd = -1}};
    struct jw_runtime runtime;
    assert(!jw_read(&snapshot,&error) && snapshot.subscription == 1 && snapshot.count == 2);
    assert(snapshot.profiles[1].index == 2 && snapshot.profiles[1].ims_apn.value &&
           snapshot.profiles[1].pcscf_pco.known && snapshot.profiles[1].pcscf_pco.value &&
           snapshot.profiles[1].has_apn_mask && snapshot.profiles[1].apn_mask == 2);
    missing = 1; assert(!jw_read(&snapshot,&error) && !snapshot.profiles[0].ims_apn.known); missing = 0;
    malformed = 1; assert(jw_read(&snapshot,&error) && !snapshot.count); malformed = 0;
    wrong_binding = 1; assert(jw_read(&snapshot,&error)); wrong_binding = 0;
    profile_truncated = 1; assert(jw_read(&snapshot,&error)); profile_truncated = 0;
    duplicate = 1; assert(jw_read(&snapshot,&error)); duplicate = 0;
    wrong_type = 1; assert(jw_read(&snapshot,&error)); wrong_type = 0;
    for (unsigned i = 0; i < 4; ++i) {
        fail_message = (unsigned[]){0xaf,0xb0,0x2a,0x2b}[i];
        transport_fail = 1; assert(jw_read(&snapshot,&error)); transport_fail = 0;
        qmi_fail = 1; assert(jw_read(&snapshot,&error) && error.code == 26); qmi_fail = 0;
    }
    no_ims = 1; assert(jw_start_ims(&session,6,1,1,&error) && !starts); no_ims = 0;
    ambiguous = 1; assert(jw_start_ims(&session,6,1,1,&error) && !starts); ambiguous = 0;
    disabled = 1; assert(jw_start_ims(&session,6,1,1,&error) && !starts); disabled = 0;
    bad_pdp = 1; assert(jw_start_ims(&session,6,1,1,&error) && !starts); bad_pdp = 0;
    missing = 1; assert(jw_start_ims(&session,6,1,1,&error) && !starts); missing = 0;
    assert(jw_start_ims(&session,5,1,1,&error) && !starts);
    fail_message = 0xa2; qmi_fail = 1;
    assert(jw_start_ims(&session,6,1,1,&error) && !starts); qmi_fail = 0;
    assert(jw_start_ims(&session,6,0,1,&error) && !starts);
    assert(jw_start_ims(&session,6,1,256,&error) && !starts);
    start_family = 6; fail_message = 0x20; qmi_fail = 1;
    assert(jw_start_ims(&session,6,1,1,&error) && error.code == 26 && session.has_end_reason &&
           session.end_reason == 14 && session.has_verbose_reason && session.verbose_type == 3 &&
           session.verbose_reason == 65 && !session.handle && session.link.fd == -1 && !stops);
    qmi_fail = 0; transport_fail = 1;
    assert(jw_start_ims(&session,6,1,1,&error) && session.uncertain && !stops); transport_fail = 0;
    unsigned before=starts;assert(jw_start_ims(&session,6,1,1,&error) && starts==before);
    memset(&session,0,sizeof(session));session.link.fd=-1;
    missing_handle = 1; assert(jw_start_ims(&session,6,1,1,&error) && session.uncertain && !stops); missing_handle = 0;
    memset(&session,0,sizeof(session));session.link.fd=-1;
    bad_handle = 1; assert(jw_start_ims(&session,6,1,1,&error) && session.uncertain && !stops); bad_handle = 0;
    memset(&session,0,sizeof(session));session.link.fd=-1;
    assert(!jw_start_ims(&session,6,1,1,&error) && session.profile == 2 && session.handle == 0x1234);
    assert(!jw_read_runtime(&session,&runtime,&error) && runtime.family.value == 6 &&
           runtime.ipv6.known && runtime.ipv6.value && !runtime.pcscf_v4.known &&
           runtime.pcscf_v6.known && runtime.pcscf_v6.value == 1 && runtime.mtu.value == 1500);
    assert(runtime.gateway6.known && runtime.gateway6.value && runtime.gateway6_prefix == 64 &&
           runtime.gateway6_address[0] == 0xfe && runtime.gateway6_address[1] == 0x80 &&
           runtime.gateway6_address[15] == 1);
    assert(runtime.ipv6_prefix == 64 && runtime.ipv6_address[0] == 0x20 &&
           runtime.ipv6_address[1] == 1 && runtime.ipv6_address[15] == 0x5a &&
           runtime.pcscf6_address[0][15] == 0xa5);
    assert(runtime.ipv4.value && !memcmp(runtime.ipv4_address,(unsigned char[]){10,0,0,2},4));
    assert(runtime.dns4_count.value==1 && !memcmp(runtime.dns4_address[0],(unsigned char[]){192,0,2,53},4));
    assert(runtime.gateway4.value && runtime.gateway4_address[3]==1 && runtime.dns6_count.value==1 && runtime.dns6_address[0][15]==0x53);
    for(unsigned i=0;i<4;++i) {
        runtime_bad_tag=(unsigned[]){0x1e,0x15,0x20,0x27}[i];
        assert(jw_read_runtime(&session,&runtime,&error) && !runtime.family.known);
    }
    runtime_bad_tag=0x26; assert(jw_read_runtime(&session,&runtime,&error) && !runtime.family.known);
    runtime_bad_tag=0; bad_ipv6_gateway_prefix=1;
    assert(jw_read_runtime(&session,&runtime,&error) && !runtime.family.known);
    bad_ipv6_gateway_prefix=0;
    runtime_bad_tag=0;
    unsigned status;
    for(packet_status=1;packet_status<=4;++packet_status)
        assert(!jw_status(&session,&status,&error) && status==packet_status);
    packet_status=5;assert(jw_status(&session,&status,&error));packet_status=2;
    assert(!jw_stop(&session,&error) && stops == 1 && !session.handle && session.link.fd == -1);
    assert(!jw_stop(&session,&error) && stops == 1);
    start_family = 4; assert(!jw_start_ims(&session,4,1,1,&error));
    fail_message = 0x21; qmi_fail = 1;
    assert(jw_stop(&session,&error) && error.code == 26 && session.link.fd == -1 && session.uncertain);
    before=stops;assert(jw_stop(&session,&error) && stops==before);
    memset(&session,0,sizeof(session));session.link.fd=-1;
    qmi_fail=0;default_apn=1;start_family=4;
    assert(!jw_start_apn(&session,"cmnet",4,1,1,&error) && session.profile==1);
    before=starts;assert(jw_start_apn(&session,"cmnet",4,1,1,&error) && starts==before);
    assert(!jw_read_runtime(&session,&runtime,&error) && runtime.family.value==4 && runtime.ipv4.value);
    assert(!jw_stop(&session,&error));
    modem_link_local = 1;
    before = starts;
    wrong_binding = 1;
    assert(jw_start_modem_link_local(&session, 1, 1, &error) && starts == before);
    wrong_binding = 0;
    assert(!jw_start_modem_link_local(&session, 1, 1, &error) && starts == before + 1);
    assert(session.profile == 0 && session.family == 6 && session.handle == 0x1234);
    assert(!jw_status(&session, &status, &error) && status == 2);
    assert(!jw_stop(&session, &error));
    assert(opens == closes);
    puts("PASS actual WDS primary1/readback, exact IMS/cmnet profile selection and dedicated modem link-local wire request, IPv4 byte order/DNS/IPv6, malformed fields, status enums, live/uncertain reuse rejection, own-handle cleanup and no global stop/config writes");
    return 0;
}
