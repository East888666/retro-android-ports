/* Exercise the actual lease against a model of the matching kernel API. */
#include "rmnet.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned assoc, vnd, phyep, vep, ingress, egress, fail_type, fail_once;
static unsigned mutation_count, unknown_once;
int jrn_exchange(struct jrn_state *s, const struct jrn_packet *q, struct jrn_packet *r)
{
    (void)s;
    unsigned type = jrn_u16(q->bytes + 2), code = 0;
    int data = 0; unsigned length = 0;
    assert(!(jrn_u16(q->bytes + 4) >> 14));
    memset(r, 0xa5, sizeof(*r)); jrn_put16(r->bytes + 2, type);
    if (fail_once && fail_type == type) { fail_once = 0; code = 4; goto result; }
    if (unknown_once && type == 0) { unknown_once = 0; return -1; }
    if (type == 2) { data = 1; length = assoc; }
    else if (type == 12) {
        assert(jrn_u32(q->bytes + 8) == 31);
        if (!vnd) code = 5;
        else { data = 1; length = 20; strcpy((char *)r->bytes + 12, JRN_VIRTUAL); }
    } else if (type == 0) { assert(!assoc); assoc = 1; ++mutation_count; }
    else if (type == 1) {
        if (phyep) code = 4;
        else { assoc = 0; ingress = egress = 0; ++mutation_count; }
    } else if (type == 3 || type == 5) {
        assert(assoc); assert(!strcmp((char *)q->bytes + 8, JRN_PHYSICAL));
        if (type == 3) egress = jrn_u32(q->bytes + 24);
        else ingress = jrn_u32(q->bytes + 24);
        ++mutation_count;
    } else if (type == 4 || type == 6) {
        data = 1; length = 28;
        jrn_put32(r->bytes + 24, type == 4 ? egress : ingress);
    } else if (type == 16) {
        assert(!vnd && jrn_u32(q->bytes + 8) == 31);
        assert(!strcmp((char *)q->bytes + 12, JRN_VIRTUAL)); vnd = 1; ++mutation_count;
    } else if (type == 7 || type == 8 || type == 9) {
        int physical = !strcmp((char *)q->bytes + 8, JRN_PHYSICAL);
        unsigned *ep = physical ? &phyep : &vep;
        assert(jrn_u32(q->bytes + 24) == 1 && assoc && vnd);
        if (type == 7) {
            assert(!*ep && q->bytes[28] == 1);
            assert(!strcmp((char *)q->bytes + 29, physical ? JRN_VIRTUAL : JRN_PHYSICAL));
            *ep = 1; ++mutation_count;
        } else if (type == 8) { assert(*ep); *ep = 0; ++mutation_count; }
        else {
            assert(*ep); data = 1; length = 40; r->bytes[28] = 1;
            strcpy((char *)r->bytes + 29, physical ? JRN_VIRTUAL : JRN_PHYSICAL);
        }
    } else if (type == 13) { assert(!phyep && !vep && vnd); vnd = 0; ++mutation_count; }
    else assert(0);
result:
    /* Reserved bits are deliberately noisy, as the real kernel does not
     * initialize them. Only the two CRD bits have a contract. */
    jrn_put16(r->bytes + 4, (data ? 2u : 1u) << 14 | 0x1234);
    jrn_put16(r->bytes + 6, data ? length : code);
    return 0;
}
static void reset(void)
{ assoc = vnd = phyep = vep = ingress = egress = fail_once = mutation_count = unknown_once = 0; }
int main(void)
{
    struct jrn_state s = {.fd = 42};
    reset(); assert(!jrn_prepare(&s)); assert(assoc && vnd && phyep && vep && ingress == 10 && egress == 10);
    assert(!jrn_release(&s)); assert(!assoc && !vnd && !phyep && !vep);
    for (unsigned i = 0; i < 5; ++i) {
        reset(); memset(&s, 0, sizeof(s));
        unsigned fails[] = {3, 5, 16, 7, 9}; fail_type = fails[i]; fail_once = 1;
        assert(jrn_prepare(&s)); assert(!jrn_release(&s)); assert(!assoc && !vnd && !phyep && !vep);
    }
    reset(); memset(&s, 0, sizeof(s)); assoc = 1;
    assert(jrn_prepare(&s)); assert(!mutation_count);
    reset(); memset(&s, 0, sizeof(s)); vnd = 1;
    assert(jrn_prepare(&s)); assert(!mutation_count);
    reset(); memset(&s, 0, sizeof(s)); unknown_once = 1;
    assert(jrn_prepare(&s) && s.uncertain); assert(jrn_release(&s));
    reset(); memset(&s, 0, sizeof(s)); assert(!jrn_prepare(&s));
    fail_type = 8; fail_once = 1; assert(jrn_release(&s));
    assert(vnd && s.virtual_ep); /* Never free a device whose EP was not released. */
    assert(!jrn_release(&s)); assert(!assoc && !vnd);
    puts("PASS actual legacy rmnet topology: mux1 both directions, format/name readback, owned reverse cleanup, partial failures, pre-existing refusal, reserved bits and uncertain transport; no real netlink or modem");
    return 0;
}
