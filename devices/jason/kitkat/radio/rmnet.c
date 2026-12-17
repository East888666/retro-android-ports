/* Matching jason-p-oss rmnet_data.h/config.c, pinned in ims-data-sources.json.
 * A primary topology owns the physical association. The secondary lane
 * owns only its VND and endpoints. Neither takes over existing state. */
#include "rmnet.h"
#include <string.h>
unsigned jrn_u16(const unsigned char *p) { return p[0] | ((unsigned)p[1] << 8); }
uint32_t jrn_u32(const unsigned char *p)
{ return jrn_u16(p) | ((uint32_t)jrn_u16(p + 2) << 16); }
void jrn_put16(unsigned char *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
void jrn_put32(unsigned char *p, uint32_t v)
{ for (unsigned i = 0; i < 4; ++i) p[i] = v >> (8 * i); }
static void init(struct jrn_packet *p, unsigned type, unsigned length, const char *dev)
{
    memset(p, 0, sizeof(*p)); jrn_put16(p->bytes + 2, type);
    jrn_put16(p->bytes + 6, length);
    if (dev) memcpy(p->bytes + 8, dev, strlen(dev) + 1);
}
static int mutation(unsigned type)
{ return type == 0 || type == 1 || type == 3 || type == 5 || type == 7 ||
         type == 8 || type == 13 || type == 16; }
static int call(struct jrn_state *s, struct jrn_packet *q, struct jrn_packet *r)
{
    unsigned type = jrn_u16(q->bytes + 2);
    s->last_message = type; s->last_code = 65535;
    if (jrn_exchange(s, q, r)) {
        if (mutation(type)) s->uncertain = 1;
        return -1;
    }
    unsigned crd = jrn_u16(r->bytes + 4) >> 14;
    if (jrn_u16(r->bytes + 2) != type || (crd != 1 && crd != 2) ||
        (mutation(type) && crd != 1)) {
        if (mutation(type)) s->uncertain = 1;
        return -1;
    }
    s->last_code = crd == 1 ? jrn_u16(r->bytes + 6) : 0;
    return 0;
}
static int success(struct jrn_state *s, struct jrn_packet *q)
{
    struct jrn_packet r;
    return call(s, q, &r) || (jrn_u16(r.bytes + 4) >> 14) != 1 || s->last_code ? -1 : 0;
}
static int association(struct jrn_state *s, unsigned *associated)
{
    struct jrn_packet q, r;
    init(&q, 2, 16, JRN_PHYSICAL);
    if (call(s, &q, &r) || (jrn_u16(r.bytes + 4) >> 14) != 2 ||
        jrn_u16(r.bytes + 6) > 1) return -1;
    /* GET_ASSOC is unusual: RETURNDATA carries a boolean in the union,
     * not a payload length. Reserved bytes are uninitialized in kernel. */
    *associated = jrn_u16(r.bytes + 6); return 0;
}
static int vnd_name(struct jrn_state *s, unsigned *absent)
{
    struct jrn_packet q, r;
    init(&q, 12, 20, NULL); jrn_put32(q.bytes + 8, s->link_local ? JRN_LOCAL_VND_ID : JRN_VND_ID);
    if (call(s, &q, &r)) return -1;
    if ((jrn_u16(r.bytes + 4) >> 14) == 1) {
        if (s->last_code != 5) return -1;
        *absent = 1; return 0;
    }
    if (jrn_u16(r.bytes + 6) != 20 ||
        !memchr(r.bytes + 12, 0, 16) || strcmp((char *)r.bytes + 12, s->link_local ? JRN_LOCAL_VIRTUAL : JRN_VIRTUAL)) return -1;
    *absent = 0; return 0;
}
int jrn_inspect(struct jrn_state *s, unsigned *associated, unsigned *absent)
{ return association(s, associated) || vnd_name(s, absent) ? -1 : 0; }
static int format(struct jrn_state *s, unsigned type, unsigned flags)
{
    struct jrn_packet q, r;
    init(&q, type, 28, JRN_PHYSICAL);
    jrn_put32(q.bytes + 24, flags);
    if (success(s, &q)) return -1;
    init(&q, type + 1, 16, JRN_PHYSICAL);
    if (call(s, &q, &r) || (jrn_u16(r.bytes + 4) >> 14) != 2 ||
        jrn_u16(r.bytes + 6) != 28 || jrn_u32(r.bytes + 24) != flags) return -1;
    return 0;
}
static int endpoint(struct jrn_state *s, const char *dev, const char *next, int set)
{
    struct jrn_packet q, r;
    init(&q, set ? 7 : 8, 40, dev); jrn_put32(q.bytes + 24, s->link_local ? JRN_LOCAL_MUX : JRN_MUX);
    if (set) { q.bytes[28] = 1; memcpy(q.bytes + 29, next, strlen(next) + 1); }
    if (success(s, &q)) return -1;
    if (!set) return 0;
    /* Ownership has already been set by the caller after acknowledged SET;
     * verification is separate so a failed GET cannot skip cleanup. */
    init(&q, 9, 40, dev); jrn_put32(q.bytes + 24, s->link_local ? JRN_LOCAL_MUX : JRN_MUX);
    if (call(s, &q, &r) || (jrn_u16(r.bytes + 4) >> 14) != 2 ||
        jrn_u16(r.bytes + 6) != 40 || r.bytes[28] != 1 ||
        !memchr(r.bytes + 29, 0, 16) || strcmp((char *)r.bytes + 29, next)) return -2;
    return 0;
}
static int prepare_vnd(struct jrn_state *s)
{
    const char *name = s->link_local ? JRN_LOCAL_VIRTUAL : JRN_VIRTUAL;
    struct jrn_packet q;
    unsigned absent;
    int rc;
    init(&q, 16, 20, NULL);
    jrn_put32(q.bytes + 8, s->link_local ? JRN_LOCAL_VND_ID : JRN_VND_ID);
    memcpy(q.bytes + 12, name, strlen(name) + 1);
    if (success(s, &q)) return -1;
    s->vnd = 1;
    if (vnd_name(s, &absent) || absent) return -1;
    rc = endpoint(s, JRN_PHYSICAL, name, 1);
    if (!rc || rc == -2) s->physical_ep = 1;
    if (rc) return -1;
    rc = endpoint(s, name, JRN_PHYSICAL, 1);
    if (!rc || rc == -2) s->virtual_ep = 1;
    return rc ? -1 : 0;
}
int jrn_prepare(struct jrn_state *s)
{
    struct jrn_packet q;
    unsigned associated, absent;
    if (s->link_local || s->associated || s->vnd || s->physical_ep || s->virtual_ep ||
        s->uncertain || jrn_inspect(s, &associated, &absent) || associated || !absent)
        return -1;
    init(&q, 0, 16, JRN_PHYSICAL);
    if (success(s, &q)) return -1;
    s->associated = 1;
    if (association(s, &associated) || !associated || format(s, 3, 10) || format(s, 5, 10))
        return -1;
    return prepare_vnd(s);
}
int jrn_prepare_primary(struct jrn_state *s)
{
    unsigned associated, absent;
    if (s->link_local || !s->associated || s->uncertain || s->vnd || s->physical_ep ||
        s->virtual_ep || jrn_inspect(s, &associated, &absent) || !associated || !absent)
        return -1;
    return prepare_vnd(s);
}
int jrn_prepare_local(struct jrn_state *s, const struct jrn_state *base)
{
    unsigned associated, absent;
    if (!base->associated || !base->vnd || !base->physical_ep || !base->virtual_ep ||
        base->uncertain || s->associated || s->vnd || s->physical_ep || s->virtual_ep ||
        s->uncertain) return -1;
    s->link_local = 1;
    if (jrn_inspect(s, &associated, &absent) || !associated || !absent) return -1;
    return prepare_vnd(s);
}
int jrn_release_vnd(struct jrn_state *s)
{
    struct jrn_packet q;
    unsigned absent;
    int rc = s->uncertain ? -1 : 0;
    if (s->virtual_ep) {
        if (endpoint(s, s->link_local ? JRN_LOCAL_VIRTUAL : JRN_VIRTUAL, NULL, 0)) rc = -1;
        else s->virtual_ep = 0;
    }
    if (s->physical_ep) {
        if (endpoint(s, JRN_PHYSICAL, NULL, 0)) rc = -1;
        else s->physical_ep = 0;
    }
    if (s->vnd && !s->physical_ep && !s->virtual_ep) {
        init(&q, 13, 4, NULL); jrn_put32(q.bytes + 8, s->link_local ? JRN_LOCAL_VND_ID : JRN_VND_ID);
        if (success(s, &q)) rc = -1; else s->vnd = 0;
    }
    if (vnd_name(s, &absent) || !absent) rc = -1;
    return rc;
}
int jrn_release(struct jrn_state *s)
{
    struct jrn_packet q;
    unsigned associated, absent;
    int rc = jrn_release_vnd(s);
    if (!rc && s->associated) {
        init(&q, 1, 16, JRN_PHYSICAL);
        if (success(s, &q)) rc = -1; else s->associated = 0;
    }
    if (jrn_inspect(s, &associated, &absent) || associated != s->link_local || !absent) rc = -1;
    return rc;
}
