/* Actual DCM protocol tests. No modem, sockets, RF or data operations. */
#include "dcm.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned char request[4096], response[64];
static size_t length;
static void put16(unsigned char *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void put32(unsigned char *p, uint32_t v)
{ for (unsigned i = 0; i < 4; ++i) p[i] = v >> (8 * i); }
static void init(unsigned message)
{
    memset(request, 0, sizeof(request)); length = 7;
    put16(request + 1, 0x5432); put16(request + 3, message);
}
static void tlv(unsigned tag, const unsigned char *p, unsigned n)
{
    request[length] = tag; put16(request + length + 1, n);
    memcpy(request + length + 3, p, n); length += 3 + n;
    put16(request + 5, length - 7);
}
static struct jdc_event check(unsigned error)
{
    struct jdc_event e;
    size_t n = jdc_response(request, length, response, sizeof(response), &e);
    if (!n || jq_validate_reply(response, n, jq_u16(request + 3), 0x5432)) {
        fprintf(stderr,"invalid response message=0x%x request_len=%zu request_valid=%d size=%zu bytes",jq_u16(request+3),length,jq_validate_request(request,length),n);
        for(size_t i=0;i<n;++i)fprintf(stderr," %02x",response[i]);
        fputc('\n',stderr);assert(0);
    }
    if (e.error != error || jq_u16(response + 12) != error) {
        fprintf(stderr, "DCM message=0x%x length=%zu expected=%u actual=%u\n",
                jq_u16(request + 3), length, error, e.error);
        assert(0);
    }
    assert(jq_u16(response + 10) == !!error);
    /* Only the result/optional instance are allowed, never fake IP/PDP data. */
    assert(n == 14 || (n == 21 && e.message == 0x2e && !error) ||
           (n == 28 && e.message == 0x20));
    return e;
}
int main(void)
{
    struct jdc_event e;
    unsigned char mask[8] = {1}, value[4] = {0}, pdp[117] = {0};
    init(0x34); tlv(1, mask, 8); e = check(0);
    assert(e.has_service_mask && e.service_mask == 1 && !e.activation);
    mask[0] = 3; init(0x34); tlv(1, mask, 8); check(0);
    mask[7] = 1; init(0x34); tlv(1, mask, 8); check(94);
    init(0x34); check(1);
    init(0x34); tlv(1, mask, 7); check(1);
    init(0x34); tlv(1, mask, 8); tlv(1, mask, 8);
    assert(!jdc_response(request, length, response, sizeof(response), &e));
    init(0x2e); check(0);
    init(0x2e); tlv(0x10, value, 1); put32(value, 2); tlv(0x11, value, 4);
    e = check(0); assert(e.has_instance && e.instance == 2);
    assert(jq_u16(response + 15) == 4 && response[14] == 0x10 && response[17] == 2);
    value[0] = 1; init(0x2e); tlv(0x10, value, 1); check(94);
    value[0] = 2; init(0x2e); tlv(0x10, value, 1); check(1);
    put32(value, 3); init(0x2e); tlv(0x11, value, 4); check(48);
    put32(value, UINT32_MAX); init(0x2e); tlv(0x11, value, 4); check(0);
    value[0] = 1; init(0x2e); tlv(0x10, value, 1);
    put32(value, 2); tlv(0x11, value, 4); e = check(94);
    assert(e.app_state && e.has_bt_request && e.bt_request && e.instance == 2);
    put32(value, 3); init(0x2e); value[0] = 1; tlv(0x10, value, 1);
    put32(value, 3); tlv(0x11, value, 4); check(48);
    unsigned char link[47] = {0};
    put16(link, 1234); put32(link + 2, 1); link[6] = 7;
    memcpy(link + 7, "fe80::1", 7);
    init(0x23); tlv(1, link, 14); e = check(94);
    assert(e.link_address && e.link_family == 1 && e.link_bytes == 7 && e.link_port_present);
    for (unsigned n = 0; n < 14; ++n) { init(0x23); tlv(1, link, n); check(1); }
    link[6] = 41; init(0x23); tlv(1, link, 47); check(1);
    link[6] = 7; put32(link + 2, 2); init(0x23); tlv(1, link, 14); check(48);
    init(0x23); check(1);
    struct jdc_control control = {0};
    put32(link + 2, 1); link[6] = 7;
    init(0x23); tlv(1, link, 14);
    size_t result = jdc_control_response(request, length, response, sizeof(response), &e, &control);
    assert(result == 14 && !e.error && e.link_recorded && control.peer_valid);
    assert(control.peer_port == 1234 && control.peer_address[0] == 0xfe && control.peer_address[15] == 1);
    assert(!jq_validate_reply(response,result,0x23,0x5432));
    link[7] = 'x'; init(0x23); tlv(1, link, 14);
    jdc_control_response(request,length,response,sizeof(response),&e,&control); assert(e.error == 94);
    link[7] = 'f'; init(0x23); tlv(1, link, 14); tlv(2,value,4);
    jdc_control_response(request,length,response,sizeof(response),&e,&control); assert(e.error == 1);
    value[0] = 1; init(0x2e); tlv(0x10,value,1); put32(value,0); tlv(0x11,value,4);
    result = jdc_control_response(request,length,response,sizeof(response),&e,&control);
    assert(result == 21 && !e.error && e.bt_failure_report && control.bt_subscribed);
    assert(!jq_validate_reply(response,result,0x2e,0x5432));
    result = jdc_bt_failure(&control,response,sizeof(response));
    assert(result == 21 && !jq_validate_indication(response,result));
    assert(jq_u16(response+3)==0x2f && response[10]==2 && response[14]==0x11);
    value[0]=0; init(0x2e); tlv(0x10,value,1);
    jdc_control_response(request,length,response,sizeof(response),&e,&control);
    assert(!e.error && !control.bt_subscribed && !jdc_bt_failure(&control,response,sizeof(response)));
    /* Aggregate: length-prefixed APN, then APN/RAT/family/profile int32s. */
    pdp[0] = 3; memcpy(pdp + 1, "ims", 3);
    put32(pdp + 8, 1); put32(pdp + 12, 1); put32(pdp + 16, 2);
    init(0x20); tlv(1, pdp, 20); e = check(94);
    assert(e.activation && e.ims_apn && !e.apn_type && e.rat == 1 && e.family == 1 && e.profile == 2);
    unsigned char context[4]; put32(context,0x78563412);
    init(0x20); tlv(1,pdp,20); tlv(0x10,context,4); put32(context,0);
    tlv(0x11,context,4); put32(context,UINT32_MAX); tlv(0x13,context,4);
    e=check(94);
    assert(e.has_sequence && e.sequence==0x78563412 && e.has_subscription && !e.subscription &&
           e.has_instance && e.instance==UINT32_MAX);
    assert(response[14]==0x11 && jq_u16(response+15)==4 && jq_u16(response+17)==0x3412 &&
           response[21]==0x12 && jq_u16(response+24)==UINT16_MAX);
    assert(!jdc_response(request,length,response,21,&e));
    /* Successful DCM activation must identify its PDP and echo transaction
     * metadata; a backend failure has no PDP ID and remains an error. */
    memset(response, 0xa5, sizeof(response));
    size_t wire = jdc_pdp_activate_reply(request, length, &e, 0, response, sizeof(response));
    assert(wire == 32 && !jq_validate_reply(response, wire, 0x20, 0x5432));
    assert(response[10] == 0 && response[14] == 0x10 && response[17] == 1);
    assert(response[18] == 0x11 && jq_u16(response + 21) == 0x3412);
    assert(response[25] == 0x12 && jq_u16(response + 28) == UINT16_MAX);
    wire = jdc_pdp_activate_reply(request, length, &e, 48, response, sizeof(response));
    assert(wire == 28 && !jq_validate_reply(response, wire, 0x20, 0x5432));
    assert(response[10] == 1 && jq_u16(response + 12) == 48 && response[14] == 0x11);
    assert(!jdc_pdp_activate_reply(request, length, &e, 0, response, 31));
    assert(!jdc_pdp_activate_reply(request, length - 1, &e, 0, response, sizeof(response)));
    request[0] = 2;
    assert(!jdc_pdp_activate_reply(request, length, &e, 0, response, sizeof(response)));
    request[0] = 0; put16(request + 3, 0x21);
    assert(!jdc_pdp_activate_reply(request, length, &e, 0, response, sizeof(response)));
    put16(request + 3, 0x20);
    /* The indication carries the shared owner's actual IPv6 /128, with the
     * same sequence and instance used by the activation request. */
    wire = jdc_pdp_activate_indication(&e, 0, 1, "2001:db8::1/128", response,
                                       sizeof(response));
    assert(wire == 51 && !jq_validate_indication(response, wire));
    assert(jq_u16(response + 3) == 0x20 && response[10] == 0 && response[14] == 1);
    assert(response[18] == 0x10 && jq_u16(response + 21) == 0x3412);
    assert(response[25] == 0x11 && response[32] == 11 &&
           !memcmp(response + 33, "2001:db8::1", 11));
    assert(response[44] == 0x12 && jq_u16(response + 47) == UINT16_MAX);
    assert(!jdc_pdp_activate_indication(&e, 0, 1, "not-an-ip/128", response,
                                        sizeof(response)));
    assert(!jdc_pdp_activate_indication(&e, 0, 1, "2001:db8::1/64", response,
                                        sizeof(response)));
    assert(!jdc_pdp_activate_indication(&e, 0, 1, "2001:db8::1/128", response, 50));
    wire = jdc_pdp_activate_indication(&e, 2, 0, NULL, response, sizeof(response));
    assert(wire == 32 && !jq_validate_indication(response, wire));
    init(0x21); value[0] = 1; tlv(1, value, 1); put32(value, UINT32_MAX); tlv(0x10, value, 4);
    e = check(94);
    memset(response, 0xa5, sizeof(response));
    wire = jdc_pdp_deactivate_reply(request, length, &e, 0, response, sizeof(response));
    assert(wire == 25 && !jq_validate_reply(response, wire, 0x21, 0x5432));
    assert(response[14] == 0x10 && response[17] == 1 && response[18] == 0x11);
    assert(!jdc_pdp_deactivate_reply(request, length, &e, 0, response, 24));
    wire = jdc_pdp_deactivate_reply(request, length, &e, 2, response, sizeof(response));
    assert(wire == 21 && !jq_validate_reply(response, wire, 0x21, 0x5432));
    assert(response[10] == 1 && jq_u16(response + 12) == 2 && response[14] == 0x11);
    init(0x20); tlv(1, pdp, 20); e = check(94);
    assert(!jdc_pdp_deactivate_reply(request, length, &e, 0, response, sizeof(response)));
    init(0x20);tlv(1,pdp,20);
    /* Every truncation must drop or report failure, never success. */
    for (size_t n = 0; n < length; ++n) {
        size_t out = jdc_response(request, n, response, sizeof(response), &e);
        assert(!out || e.error);
    }
    /* Sequence/subscription/slot/instance fields are parsed, not printed as secrets. */
    put32(value, 17); tlv(0x10, value, 4);
    put32(value, 0); tlv(0x11, value, 4);
    put32(value, 2); tlv(0x12, value, 4);
    put32(value, 1); tlv(0x13, value, 4); e = check(94);
    assert(e.has_subscription && !e.subscription && e.has_slot && e.slot == 2 && e.has_instance && e.instance == 1);
    pdp[1] = 'x'; init(0x20); tlv(1, pdp, 20); e = check(94); assert(!e.ims_apn);
    put32(pdp + 16, UINT32_MAX); init(0x20); tlv(1, pdp, 20);
    e = check(94); assert(e.profile_default);
    put32(pdp + 16, 256); init(0x20); tlv(1, pdp, 20); check(48);
    init(0x20); tlv(1, pdp, 19); check(1);
    init(0x21); tlv(1, value, 1); check(94);
    init(0x7777); check(94);
    init(0x2e); tlv(1, value, 1); check(1); /* Unknown mandatory tag. */
    init(0x2e); tlv(0xe0, value, 4); check(0); /* Unknown optional tag. */
    init(0x34); tlv(1, mask, 8); request[0] = 2;
    assert(!jdc_response(request, length, response, sizeof(response), &e));
    request[0] = 4; assert(!jdc_response(request, length, response, sizeof(response), &e));
    assert(!jdc_response(NULL, 0, response, sizeof(response), &e));
    assert(!jdc_response(request, length, response, 13, &e));
    /* Deterministic malformed-input coverage under ASan/UBSan. */
    uint32_t rng = 0x8badf00d;
    for (unsigned i = 0; i < 20000; ++i) {
        rng = rng * 1664525u + 1013904223u; size_t n = rng % sizeof(request);
        for (size_t j = 0; j < n; ++j) {
            rng = rng * 1664525u + 1013904223u; request[j] = rng >> 24;
        }
        size_t out = jdc_response(request, n, response, sizeof(response), &e);
        if (out) assert(!jq_validate_reply(response, out, jq_u16(request + 3), jq_u16(request + 1)));
    }
    puts("PASS actual DCM: service notification, no-BT registration, strict PDP aggregate/optional fields, explicit unsupported data, truncation/duplicate/unknown TLVs and malformed frames; no modem operations");
    return 0;
}
