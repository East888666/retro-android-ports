/* Real controller against scripted endpoints. No device, socket or RF use. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../devices/jason/kitkat/radio/ims_control.c"
static unsigned opens, closes, sets, exchange_count;
static unsigned fail_at, bind_wrong, omit, disabled, malformed, changed, timeout;
static unsigned char messages[128];
static unsigned ims_enabled;
static void tlv(struct jq_reply *r, unsigned tag, unsigned value, unsigned size)
{
    size_t at = r->size;
    r->bytes[at] = tag; r->bytes[at+1] = size; r->bytes[at+2] = 0;
    for (unsigned i = 0; i < size; ++i) r->bytes[at+3+i] = value >> (8*i);
    r->size += 3+size;
}
int jq_link_open(unsigned service, struct jq_link *link)
{
    assert(service == 0x12 || service == 0x21);
    ++opens; link->fd = service; link->service = service; return 0;
}
void jq_link_close(struct jq_link *link)
{ if (link->fd >= 0) ++closes; link->fd = -1; }
int jq_link_poll(struct jq_link *link, jq_indication_fn cb, void *opaque)
{
    struct jq_reply r;
    memset(&r, 0, sizeof(r)); r.size = 7; r.bytes[0] = 4;
    r.bytes[3] = link->service == 0x21 ? 0x23 : 0x91; cb(&r, opaque); return 0;
}
int jq_link_exchange(struct jq_link *link, unsigned message, const unsigned char *data,
                     size_t size, struct jq_reply *r, jq_indication_fn cb, void *opaque)
{
    assert(link->fd >= 0 && cb && opaque && exchange_count < sizeof(messages));
    messages[exchange_count++] = message;
    memset(r, 0, sizeof(*r)); r->size = 7;
    if (message == 0x33 || message == 0x98) {
        const unsigned char expected[] = {message == 0x33 ? 0x10 : 1,4,0,0,0,0,0};
        assert(size == sizeof(expected) && !memcmp(expected, data, size));
    } else if (message == 0x22) {
        const unsigned char expected[] = {0x10,1,0,1,0x11,1,0,1,0x13,1,0,1};
        assert(size == sizeof(expected) && !memcmp(expected, data, size));
    } else if (message == 0x8f) {
        const unsigned char enable[] = {0x18,1,0,1}, disable[] = {0x18,1,0,0};
        assert(link->service == 0x12 && size == sizeof(enable));
        assert(!memcmp(enable,data,size) || !memcmp(disable,data,size));
        ims_enabled = data[3]; ++sets;
        if (timeout) return -1;
    } else assert(!size && !data);
    tlv(r, 2, fail_at == exchange_count ? 0x00460001 : 0, 4);
    if (message == 0x34) tlv(r, 0x10, bind_wrong, 4);
    if (message == 0x20) tlv(r, 0x12, 0, 4);
    if (message == 0x28) tlv(r, 0x10, 0, 1);
    assert(message != 0x26); /* deprecated, fails on real target */
    if (message == 0x90 && !omit) {
        tlv(r, 0x11, disabled ? 0 : 1, 1);
        tlv(r, 0x13, 1, 1); tlv(r, 0x15, changed && sets ? 1 : 0, 1);
        tlv(r, 0x19, malformed ? 2 : ims_enabled, 1); tlv(r, 0x1b, 1, 1);
    }
    return 0;
}
static void reset(void)
{
    opens = closes = sets = exchange_count = 0;
    fail_at = bind_wrong = omit = disabled = malformed = changed = timeout = 0;
    ims_enabled = 1;
}
int main(void)
{
    struct jic_session s;
    reset(); jic_init(&s); assert(jic_start(&s));
    assert(!jic_open(&s) && s.registration_known && !s.registration && !s.pdp && !sets);
    assert(!jic_start(&s) && s.attempted && s.accepted && s.confirmed && sets == 2);
    assert(ims_enabled && !s.disabled);
    assert(jic_start(&s) && sets == 2); /* no implicit repeat */
    assert(!jic_restore(&s) && sets == 2);
    assert(!jic_poll(&s) && s.imsa_indications == 1 && s.imss_indications == 1);
    jic_close(&s); assert(opens == closes && s.imsa.fd == -1 && s.imss.fd == -1);
    for (unsigned failure = 1; failure <= 7; ++failure) {
        reset(); jic_init(&s); fail_at = failure;
        assert(jic_open(&s)); assert(!sets); jic_close(&s); assert(opens == closes);
    }
    reset(); jic_init(&s); bind_wrong = 1; assert(jic_open(&s)); jic_close(&s);
    reset(); jic_init(&s); omit = 1; assert(jic_open(&s)); jic_close(&s);
    reset(); jic_init(&s); disabled = 1; assert(jic_open(&s)); jic_close(&s);
    reset(); jic_init(&s); malformed = 1; assert(jic_open(&s)); jic_close(&s);
    reset(); jic_init(&s); assert(!jic_open(&s)); timeout = 1;
    assert(jic_start(&s) && s.attempted && !s.accepted && sets == 1);
    timeout = 0;
    assert(!jic_restore(&s) && ims_enabled && sets == 2);
    assert(!jic_restore(&s) && sets == 2);
    assert(jic_start(&s) && sets == 2); jic_close(&s);
    reset(); jic_init(&s); assert(!jic_open(&s)); changed = 1;
    assert(jic_start(&s) && s.accepted && !s.confirmed); jic_close(&s);
    puts("PASS actual IMS controller: bound clients, IMS off/on edge and readback, restoration after uncertain SET and no blind retry");
    return 0;
}
