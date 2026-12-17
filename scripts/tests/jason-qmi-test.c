#include "qmi.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct jq_reply frame(unsigned message)
{
    struct jq_reply r = {{2, 1, 0, message & 255, message >> 8, 7, 0,
                          2, 4, 0, 0, 0, 0, 0}, 14};
    return r;
}
static void append(struct jq_reply *r, unsigned type, const unsigned char *p, size_t n)
{
    assert(r->size + n + 3 <= sizeof(r->bytes));
    r->bytes[r->size++] = type; r->bytes[r->size++] = n & 255; r->bytes[r->size++] = n >> 8;
    memcpy(r->bytes + r->size, p, n); r->size += n;
    r->bytes[5] = (r->size - 7) & 255; r->bytes[6] = (r->size - 7) >> 8;
}
static int unhex(const char *p, unsigned char *out)
{
    unsigned value; int size = 0;
    while (*p) { assert(sscanf(p, "%2x", &value) == 1); out[size++] = value; p += 2; }
    return size;
}
int main(void)
{
    struct jq_reply r = frame(0x2f), bad;
    struct jq_sim sim;
    struct jq_network net;
    unsigned char payload[256];
    unsigned char serving[] = {1, 1, 1, 2, 1, 8}, roam[] = {1};
    unsigned char plmn[] = {0xcc, 1, 1, 0, 4, 't', 'e', 's', 't'};
    unsigned char pcs[] = {0xcc, 1, 1, 0, 0};
    int n = unhex("0001ffffffffffff020200000003000100000000010207020b000010a0000000871002ff86ffff89ffffffff0003030a01030a", payload);
    append(&r, 0x10, payload, n);
    assert(!jq_validate(r.bytes, r.size, 0x2f));
    assert(!jq_sim_parse(&r, &sim));
    assert(sim.slot == 2 && sim.app_type == 2 && sim.app_state == 7 && sim.primary == 0x100 && sim.aid_size == 16);
    for (size_t i = 0; i < r.size; ++i) assert(jq_validate(r.bytes, i, 0x2f));
    bad = r; bad.bytes[1] = 2; assert(jq_validate(bad.bytes, bad.size, 0x2f));
    bad = r; bad.bytes[0] = 4; assert(jq_validate(bad.bytes, bad.size, 0x2f));
    bad = r; bad.bytes[12] = 74; assert(jq_validate(bad.bytes, bad.size, 0x2f));
    bad = r; append(&bad, 0x10, payload, n); assert(jq_validate(bad.bytes, bad.size, 0x2f));
    bad = r; bad.bytes[10] = 1; bad.bytes[12] = 74;
    assert(!jq_validate_result(bad.bytes, bad.size, 0x2f));
    assert(jq_validate(bad.bytes, bad.size, 0x2f));
    /* Every truncated UIM payload must fail parsing, independent of outer length. */
    for (int i = 0; i < n; ++i) {
        bad = frame(0x2f); append(&bad, 0x10, payload, i);
        assert(jq_sim_parse(&bad, &sim));
    }
    payload[0] = 0xff; payload[1] = 0xff;
    bad = frame(0x2f); append(&bad, 0x10, payload, n);
    assert(!jq_sim_parse(&bad, &sim) && sim.slot == 2 && sim.primary == 0xffff);
    bad = frame(0x24); append(&bad, 1, serving, sizeof(serving)); append(&bad, 0x10, roam, 1);
    append(&bad, 0x12, plmn, sizeof(plmn)); append(&bad, 0x27, pcs, sizeof(pcs));
    assert(!jq_network_parse(&bad, &net));
    assert(net.registration == 1 && net.technology == 14 && net.roaming == 1 && !strcmp(net.numeric, "46001") && !strcmp(net.name, "test"));
    pcs[4] = 1; r = frame(0x24); append(&r, 1, serving, sizeof(serving));
    append(&r, 0x12, plmn, sizeof(plmn)); append(&r, 0x27, pcs, sizeof(pcs));
    assert(!jq_network_parse(&r, &net) && !strcmp(net.numeric, "460001"));
    r = frame(0x24); append(&r, 1, serving, sizeof(serving)); append(&r, 0x12, plmn, sizeof(plmn));
    assert(!jq_network_parse(&r, &net) && !net.numeric[0]);
    serving[4] = 2; r = frame(0x24); append(&r, 1, serving, sizeof(serving));
    assert(jq_network_parse(&r, &net));
    bad = frame(0x2f); bad.bytes[1] = 7;
    assert(!jq_validate_reply(bad.bytes, bad.size, 0x2f, 7));
    assert(jq_validate_reply(bad.bytes, bad.size, 0x2f, 8));
    bad = frame(1); bad.bytes[0] = 4; bad.bytes[1] = 0;
    assert(!jq_validate_indication(bad.bytes, bad.size));
    bad.bytes[1] = 1; assert(!jq_validate_indication(bad.bytes, bad.size));
    assert(jq_validate_indication(bad.bytes, bad.size - 1));
    puts("PASS QMI result/header/TLV validation, truncated UIM streams, actual slot2 USIM, LTE registration and PLMN digit widths");
    return 0;
}
