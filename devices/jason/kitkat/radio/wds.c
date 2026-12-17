/* SDM660 qmi/data WDS v1. Unlike IMSA/IMSS, PRIMARY is 1 here.
 * Profile discovery uses client bind/readback and GET settings.
 * The separate manual path owns a temporary IMS-profile call.
 * No APN credentials, subscriber identity or profile names are exposed.
 */
#include "wds.h"
#include <string.h>
#include <strings.h>

static int exchange(struct jq_link *link, unsigned message,
                    const unsigned char *data, size_t size,
                    struct jq_reply *reply, struct jw_error *error)
{
    const unsigned char *p; size_t n;
    reply->size = 0;
    error->message = message; error->result = error->code = 65535;
    if (jq_link_exchange(link, message, data, size, reply, NULL, NULL)) return -1;
    p = jq_tlv(reply, 2, &n);
    if (!p || n != 4) return -1;
    error->result = jq_u16(p); error->code = jq_u16(p + 2);
    return error->result || error->code ? -1 : 0;
}
static unsigned u32(const unsigned char *p)
{ return jq_u16(p) | ((uint32_t)jq_u16(p + 2) << 16); }
static int bind_primary(struct jq_link *link, struct jq_reply *reply, struct jw_error *error)
{
    const unsigned char primary[] = {1,4,0,1,0,0,0};
    const unsigned char *p; size_t n;
    if (exchange(link, 0xaf, primary, sizeof(primary), reply, error) ||
        exchange(link, 0xb0, NULL, 0, reply, error)) return -1;
    p = jq_tlv(reply, 0x10, &n);
    return !p || n != 4 || u32(p) != 1 ? -1 : 0;
}
static int field(const struct jq_reply *r, unsigned tag, unsigned max, struct jw_flag *f)
{
    size_t n; const unsigned char *p = jq_tlv(r, tag, &n);
    if (!p) return 0;
    if (n != 1 || *p > max) return -1;
    f->known = 1; f->value = *p; return 0;
}
static int settings(const struct jq_reply *r, struct jw_profile *out)
{
    const unsigned char *p; size_t n;
    if (field(r, 0x11, 3, &out->pdp_type) || field(r, 0x2f, 1, &out->disabled) ||
        field(r, 0x1f, 1, &out->pcscf_pco) || field(r, 0x22, 1, &out->im_cn)) return -1;
    p = jq_tlv(r, 0x14, &n);
    if (p) {
        if (n > 150 || memchr(p, 0, n)) return -1;
        memcpy(out->apn, p, n); out->apn[n] = 0;
        out->ims_apn.known = 1;
        out->ims_apn.value = n == 3 && (p[0] == 'i' || p[0] == 'I') &&
            (p[1] == 'm' || p[1] == 'M') && (p[2] == 's' || p[2] == 'S');
    }
    p = jq_tlv(r, 0xdd, &n);
    if (p) {
        if (n != 8) return -1;
        out->has_apn_mask = 1;
        out->apn_mask = u32(p) | ((uint64_t)u32(p + 4) << 32);
    }
    return 0;
}
static int profiles(const struct jq_reply *r, struct jw_snapshot *out)
{
    const unsigned char *p; size_t n, i = 1;
    unsigned char seen[256] = {0};
    p = jq_tlv(r, 1, &n);
    if (!p || !n) return -1;
    out->count = p[0];
    for (unsigned k = 0; k < out->count; ++k) {
        unsigned type, index, length;
        if (n - i < 3) return -1;
        type = p[i++]; index = p[i++]; length = p[i++];
        if (type || seen[index]++ || length > 50 || length > n - i) return -1;
        out->profiles[k].index = index; i += length;
    }
    return i == n ? 0 : -1;
}
int jw_read(struct jw_snapshot *out, struct jw_error *error)
{
    struct jq_link link = {.fd = -1};
    struct jq_reply reply;
    /* WDS_PRIMARY_SUBS=1, independent of IMSA_PRIMARY_SUBS=0. */
    const unsigned char threegpp[] = {0x10,1,0,0};
    int rc = -1;
    if (!out || !error) return -1;
    memset(out, 0, sizeof(*out));
    error->message = 0; error->result = error->code = 65535;
    if (jq_link_open(1, &link)) return -1;
    if (bind_primary(&link, &reply, error)) goto done;
    out->subscription = 1;
    if (exchange(&link, 0x2a, threegpp, sizeof(threegpp), &reply, error) ||
        profiles(&reply, out)) goto done;
    for (unsigned i = 0; i < out->count; ++i) {
        unsigned char profile[] = {1,2,0,0,0};
        profile[4] = out->profiles[i].index;
        if (exchange(&link, 0x2b, profile, sizeof(profile), &reply, error) ||
            settings(&reply, &out->profiles[i])) goto done;
    }
    rc = 0;
done:
    jq_link_close(&link);
    if (rc) memset(out, 0, sizeof(*out));
    return rc;
}

static int prepare_start(struct jw_session *session, unsigned endpoint,
                         unsigned mux, struct jw_error *error)
{
    if (!session || !error || session->link.fd >= 0 || session->handle ||
        session->uncertain) return -1;
    memset(session, 0, sizeof(*session)); session->link.fd = -1;
    error->message = 0; error->result = error->code = 65535;
    return !endpoint || mux > 255 ? -1 : 0;
}

/* The QMI socket is a control path. Bind this client to the kernel-reported
 * embedded IPA endpoint and mux; the bind does not change global format. */
static int bind_mux(struct jq_link *link, unsigned endpoint, unsigned mux,
                    struct jq_reply *reply, struct jw_error *error)
{
    unsigned char bind[] = {0x10,8,0,4,0,0,0,0,0,0,0, 0x11,1,0,0};
    for (unsigned i = 0; i < 4; ++i) bind[7 + i] = endpoint >> (8 * i);
    bind[14] = mux;
    return exchange(link, 0xa2, bind, sizeof(bind), reply, error);
}

/* A distinct client owns the call. Keep uncertainty on a missing START
 * result or unusable handle so callers do not issue another START blindly. */
static int start_network(struct jw_session *session, const unsigned char *request,
                         size_t size, unsigned profile, unsigned family,
                         struct jw_error *error)
{
    struct jq_reply reply;
    const unsigned char *p;
    size_t n;
    if (exchange(&session->link, 0x20, request, size, &reply, error)) {
        /* A timeout/malformed result does not prove START was rejected. */
        if (error->result == 65535 || error->result != 1 || !error->code)
            session->uncertain = 1;
        p = jq_tlv(&reply, 0x10, &n);
        if (p && n == 2) { session->has_end_reason = 1; session->end_reason = jq_u16(p); }
        p = jq_tlv(&reply, 0x11, &n);
        if (p && n == 4) {
            session->has_verbose_reason = 1;
            session->verbose_type = jq_u16(p); session->verbose_reason = jq_u16(p + 2);
        }
        goto fail;
    }
    p = jq_tlv(&reply, 1, &n);
    if (!p || n != 4 || !u32(p) || u32(p) == UINT32_MAX) {
        session->uncertain = 1; goto fail;
    }
    session->handle = u32(p); session->profile = profile; session->family = family;
    return 0;
fail:
    jq_link_close(&session->link); return -1;
}

int jw_start_apn(struct jw_session *session, const char *apn, unsigned family,
                 unsigned endpoint, unsigned mux_id, struct jw_error *error)
{
    struct jw_snapshot snapshot;
    struct jq_reply reply;
    struct jw_profile checked;
    unsigned chosen = 0, matches = 0;
    unsigned char get[] = {1,2,0,0,0};
    unsigned char start[] = {0x19,1,0,0, 0x30,1,0,1, 0x31,1,0,0,
                             0x35,1,0,1, 0x38,4,0,2,0,0,0};
    if (prepare_start(session, endpoint, mux_id, error) || !apn || !*apn ||
        strnlen(apn, 151) > 150 || (family != 4 && family != 6)) return -1;
    if (jw_read(&snapshot, error)) return -1;
    for (unsigned i = 0; i < snapshot.count; ++i) {
        struct jw_profile *item = &snapshot.profiles[i];
        if (!item->ims_apn.known || strcasecmp(item->apn, apn) ||
            !item->disabled.known || item->disabled.value ||
            !item->pdp_type.known ||
            !(item->pdp_type.value == 3 || item->pdp_type.value == (family == 4 ? 0u : 2u))) continue;
        chosen = item->index; ++matches;
    }
    /* Fail closed on none/ambiguous profiles; profile names are not selectors. */
    error->message = 0; error->result = error->code = 65535;
    if (matches != 1 || jq_link_open(1, &session->link)) return -1;
    if (bind_primary(&session->link, &reply, error)) goto fail;
    get[4] = chosen;
    memset(&checked, 0, sizeof(checked));
    if (exchange(&session->link, 0x2b, get, sizeof(get), &reply, error) ||
        settings(&reply, &checked) || !checked.ims_apn.known || strcasecmp(checked.apn, apn) ||
        !checked.disabled.known || checked.disabled.value || !checked.pdp_type.known ||
        !(checked.pdp_type.value == 3 || checked.pdp_type.value == (family == 4 ? 0u : 2u))) goto fail;
    if (bind_mux(&session->link, endpoint, mux_id, &reply, error)) goto fail;
    start[3] = family; start[11] = chosen;
    /* QMI WDS APN type is a mask: default/internet=1, IMS=2. */
    start[19] = !strcasecmp(apn, "ims") ? 2 : 1;
    return start_network(session, start, sizeof(start), chosen, family, error);
fail:
    jq_link_close(&session->link); return -1;
}

int jw_start_modem_link_local(struct jw_session *session, unsigned endpoint,
                              unsigned mux, struct jw_error *error)
{
    struct jq_reply reply;
    /* IPv6, embedded, WDS_EXT_TECH_PREF_MODEM_LINK_LOCAL (0x8888).
     * The donor DSI leaves APN and profile unspecified for this local link. */
    const unsigned char request[] = {0x19,1,0,6, 0x34,2,0,0x88,0x88, 0x35,1,0,1};
    if (prepare_start(session, endpoint, mux, error) ||
        jq_link_open(1, &session->link)) return -1;
    if (bind_primary(&session->link, &reply, error) ||
        bind_mux(&session->link, endpoint, mux, &reply, error)) {
        jq_link_close(&session->link);
        return -1;
    }
    return start_network(session, request, sizeof(request), 0, 6, error);
}

int jw_start_ims(struct jw_session *s, unsigned family, unsigned endpoint,
                  unsigned mux, struct jw_error *e)
{ return jw_start_apn(s, "ims", family, endpoint, mux, e); }

/* WDS IPv4 values are little-endian uint32 numerics, whereas IPv6 is an
 * array of network-order bytes. Convert IPv4 once at the wire boundary. */
static int ipv4(const struct jq_reply *r, unsigned tag, struct jw_flag *f,
                 unsigned char out[4])
{
    size_t n; const unsigned char *p = jq_tlv(r, tag, &n);
    if (!p) return 0;
    if (n != 4) return -1;
    f->known = 1; f->value = u32(p) != 0;
    for (unsigned i = 0; i < 4; ++i) out[i] = p[3 - i];
    return 0;
}
/* Keep IP/P-CSCF data in memory for the backend; never log the addresses. */
int jw_read_runtime(struct jw_session *session, struct jw_runtime *out, struct jw_error *error)
{
    struct jq_reply reply;
    struct jw_runtime status;
    /* IP, DNS, gateway, P-CSCF, MTU and family; no credentials/MSISDN. */
    const unsigned char request[] = {0x10,4,0,0x10,0xab,0,0};
    const unsigned char *p; size_t n;
    if (!session || !out || !error || session->link.fd < 0 || !session->handle) return -1;
    memset(out, 0, sizeof(*out)); memset(&status, 0, sizeof(status));
    if (exchange(&session->link, 0x2d, request, sizeof(request), &reply, error) ||
        field(&reply, 0x2b, 6, &status.family)) return -1;
    if (status.family.known && status.family.value != 4 && status.family.value != 6) return -1;
    if (status.family.known && status.family.value != session->family) return -1;
    if (ipv4(&reply, 0x1e, &status.ipv4, status.ipv4_address) ||
        ipv4(&reply, 0x20, &status.gateway4, status.gateway4_address) ||
        ipv4(&reply, 0x21, &status.subnet4, status.subnet4_address)) return -1;
    for (unsigned i = 0; i < 2; ++i) {
        struct jw_flag dns = {0}; unsigned char address[4];
        if (ipv4(&reply, 0x15 + i, &dns, address)) return -1;
        if (dns.known) status.dns4_count.known = 1;
        if (dns.value) memcpy(status.dns4_address[status.dns4_count.value++], address, 4);
        p = jq_tlv(&reply, 0x27 + i, &n);
        if (p) {
            unsigned any = 0;
            if (n != 16) return -1;
            status.dns6_count.known = 1;
            for (unsigned j = 0; j < 16; ++j) any |= p[j];
            if (any) memcpy(status.dns6_address[status.dns6_count.value++], p, 16);
        }
    }
    p = jq_tlv(&reply, 0x25, &n);
    if (p) {
        unsigned any = 0;
        if (n != 17 || p[16] > 128) return -1;
        for (unsigned i = 0; i < 16; ++i) any |= p[i];
        status.ipv6.known = 1; status.ipv6.value = !!any;
        memcpy(status.ipv6_address, p, 16); status.ipv6_prefix = p[16];
    }
    /* Qualcomm WDS IPv6 gateway TLV0x26 is a 16-byte address plus prefix. */
    p = jq_tlv(&reply, 0x26, &n);
    if (p) {
        unsigned any = 0;
        if (n != 17 || p[16] > 128) return -1;
        for (unsigned i = 0; i < 16; ++i) any |= p[i];
        status.gateway6.known = 1; status.gateway6.value = !!any;
        memcpy(status.gateway6_address, p, 16);
        status.gateway6_prefix = p[16];
    }
    p = jq_tlv(&reply, 0x29, &n);
    if (p) {
        if (n != 4 || !u32(p)) return -1;
        status.mtu.known = 1; status.mtu.value = u32(p);
    }
    for (unsigned i = 0; i < 2; ++i) {
        struct jw_flag *f = i ? &status.pcscf_v6 : &status.pcscf_v4;
        unsigned width = i ? 16 : 4;
        p = jq_tlv(&reply, i ? 0x2e : 0x23, &n);
        if (!p) continue;
        if (!n || p[0] > 20 || n != (size_t)1 + (size_t)p[0] * width) return -1;
        f->known = 1; f->value = p[0];
        if (i) memcpy(status.pcscf6_address, p + 1, (size_t)p[0] * 16);
    }
    *out = status; return 0;
}
int jw_status(struct jw_session *s, unsigned *state, struct jw_error *e)
{
    struct jq_reply r; const unsigned char *p; size_t n;
    if (!s || !state || !e || s->link.fd < 0 || !s->handle || s->uncertain ||
        exchange(&s->link, 0x22, NULL, 0, &r, e)) return -1;
    p = jq_tlv(&r, 1, &n);
    if (!p || n != 1 || *p < 1 || *p > 4) return -1;
    *state = *p; return 0;
}
int jw_stop(struct jw_session *session, struct jw_error *error)
{
    struct jq_reply reply;
    unsigned char stop[] = {1,4,0,0,0,0,0};
    int rc = 0;
    if (!session || !error) return -1;
    if (session->uncertain || (session->handle && session->stop_attempted)) return -1;
    if (session->handle) {
        if (session->link.fd < 0 || session->handle == UINT32_MAX) return -1;
        for (unsigned i = 0; i < 4; ++i) stop[3 + i] = session->handle >> (8 * i);
        session->stop_attempted = 1;
        rc = exchange(&session->link, 0x21, stop, sizeof(stop), &reply, error);
        if (!rc) session->handle = 0;
        else session->uncertain = 1;
    }
    jq_link_close(&session->link); return rc;
}
