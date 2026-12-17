#include "ims_donor_protocol.h"
#include "ims.h"
#include <string.h>

#define JDP_MAX_FRAME 4096

static size_t put_varint(unsigned char *p, uint32_t v)
{
    size_t n = 0;
    while (v >= 0x80) { p[n++] = (unsigned char)(v | 0x80); v >>= 7; }
    p[n++] = (unsigned char)v;
    return n;
}

static size_t encode_service(unsigned char *out, size_t capacity,
                             unsigned call_type, unsigned service_status,
                             unsigned registration)
{
    unsigned char access[16], info[32];
    size_t a = 0, i = 0, prefix;
    /* StatusForAccessTech: LTE, status, and donor Registration state. */
    access[a++] = 0x08; a += put_varint(access + a, 14); /* RADIO_TECH_LTE */
    access[a++] = 0x10; a += put_varint(access + a, service_status);
    access[a++] = 0x22; access[a++] = 2; /* Registration.state */
    access[a++] = 0x08; access[a++] = (unsigned char)registration;
    /* Info: valid, call type, aggregate status, LTE access status. */
    info[i++] = 0x08; info[i++] = 1;
    info[i++] = 0x18; i += put_varint(info + i, call_type);
    info[i++] = 0x20; i += put_varint(info + i, service_status);
    info[i++] = 0x3a; i += put_varint(info + i, (uint32_t)a);
    memcpy(info + i, access, a); i += a;
    if (!out || i > 127 || capacity < 2 + i) return 0;
    out[0] = 0x12; /* SrvStatusList.srvStatusInfo, repeated field 2 */
    prefix = put_varint(out + 1, (uint32_t)i);
    memcpy(out + 1 + prefix, info, i);
    return 1 + prefix + i;
}

size_t jdp_encode_service_status_body(const struct ji_status *status,
                                      unsigned char *out, size_t capacity)
{
    unsigned char voice[64], sms[64];
    size_t v, s;
    unsigned voice_status, sms_status;
    unsigned registration;
    if (!status || !out) return 0;
    /* IMSA: unavailable=0, limited=1, available=2. Missing status stays
     * UNKNOWN; never infer modem capability from registration alone. */
    voice_status = status->has_voice ?
        (status->voice == 0 ? 0u : status->voice == 1 ? 3u : 1u) : 4u;
    sms_status = status->has_sms ?
        (status->sms == 0 ? 0u : status->sms == 1 ? 3u : 1u) : 4u;
    if ((status->has_voice && status->voice > 2) ||
        (status->has_sms && status->sms > 2)) return 0;
    registration = status->registration == JI_REG_REGISTERED ? 1u : 2u;
    v = encode_service(voice, sizeof(voice), 1, voice_status, registration);
    s = encode_service(sms, sizeof(sms), 6, sms_status, registration);
    if (!v || !s || capacity < v + s) return 0;
    memcpy(out, voice, v); memcpy(out + v, sms, s);
    return v + s;
}

static int varint(const unsigned char *p, size_t n, size_t *offset,
                  uint32_t *value)
{
    uint32_t result = 0;
    unsigned shift = 0;
    while (*offset < n && shift < 35) {
        unsigned char b = p[(*offset)++];
        result |= (uint32_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) { *value = result; return 0; }
        shift += 7;
    }
    return -1;
}

static int skip_field(const unsigned char *p, size_t n, size_t *offset,
                      unsigned wire)
{
    uint32_t length;
    switch (wire) {
    case 0: return varint(p, n, offset, &length);
    case 1: if (n - *offset < 8) return -1; *offset += 8; return 0;
    case 2:
        if (varint(p, n, offset, &length) || length > n - *offset) return -1;
        *offset += length; return 0;
    case 5: if (n - *offset < 4) return -1; *offset += 4; return 0;
    default: return -1;
    }
}

static int parse_tag(const unsigned char *p, size_t n, struct jdp_request *r)
{
    size_t i = 0;
    unsigned has_type = 0, has_id = 0;
    memset(r, 0, sizeof(*r));
    while (i < n) {
        uint32_t key, value;
        unsigned field, wire;
        if (varint(p, n, &i, &key) || !key) return -1;
        field = key >> 3; wire = key & 7;
        if (field == 1 && wire == 5) {
            if (n - i < 4) return -1;
            r->token = (uint32_t)p[i] | ((uint32_t)p[i+1] << 8) |
                       ((uint32_t)p[i+2] << 16) | ((uint32_t)p[i+3] << 24);
            i += 4;
        } else if ((field == 2 || field == 3 || field == 4) && wire == 0) {
            if (varint(p, n, &i, &value)) return -1;
            if (field == 2) { r->type = value; has_type = 1; }
            else if (field == 3) { r->id = value; has_id = 1; }
            else r->error = value;
        } else if (skip_field(p, n, &i, wire)) return -1;
    }
    return has_type && has_id ? 0 : -1;
}

int jdp_decode_frame(const unsigned char *frame, size_t size,
                     struct jdp_request *request)
{
    size_t n, tag_size;
    if (!frame || !request || size < 5) return -1;
    n = ((size_t)frame[0] << 24) | ((size_t)frame[1] << 16) |
        ((size_t)frame[2] << 8) | frame[3];
    if (n > JDP_MAX_FRAME || n != size - 4) return -1;
    tag_size = frame[4];
    if (!tag_size || tag_size > n - 1) return -1;
    return parse_tag(frame + 5, tag_size, request);
}

size_t jdp_encode_frame(unsigned char *out, size_t cap,
                        uint32_t token, unsigned type, unsigned id,
                        unsigned error, const unsigned char *body,
                        size_t body_size)
{
    unsigned char tag[32];
    size_t t = 0, payload, total;
    if (!out || (body_size && !body)) return 0;
    tag[t++] = 0x0d;
    tag[t++] = (unsigned char)token;
    tag[t++] = (unsigned char)(token >> 8);
    tag[t++] = (unsigned char)(token >> 16);
    tag[t++] = (unsigned char)(token >> 24);
    tag[t++] = 0x10; t += put_varint(tag + t, type);
    tag[t++] = 0x18; t += put_varint(tag + t, id);
    tag[t++] = 0x20; t += put_varint(tag + t, error);
    payload = 1 + t + body_size;
    total = 4 + payload;
    if (t > 255 || payload > JDP_MAX_FRAME || total > cap) return 0;
    out[0] = (unsigned char)(payload >> 24);
    out[1] = (unsigned char)(payload >> 16);
    out[2] = (unsigned char)(payload >> 8);
    out[3] = (unsigned char)payload;
    out[4] = (unsigned char)t;
    memcpy(out + 5, tag, t);
    if (body_size) memcpy(out + 5 + t, body, body_size);
    return total;
}

unsigned jdp_registration_state(unsigned state)
{
    return state == JI_REG_REGISTERED ? 1u : 2u;
}

int jdp_decode_registration_body(const unsigned char *body, size_t size,
                                 unsigned *state)
{
    size_t offset = 0;
    unsigned found = 0;
    uint32_t parsed = 0;
    if ((!body && size) || !state) return -1;
    while (offset < size) {
        uint32_t key, value;
        unsigned field, wire;
        if (varint(body, size, &offset, &key) || !key) return -1;
        field = key >> 3;
        wire = key & 7;
        if (!field) return -1;
        if (field == 1) {
            if (wire != 0 || found || varint(body, size, &offset, &value) ||
                value < 1 || value > 2) return -1;
            parsed = value;
            found = 1;
        } else if (skip_field(body, size, &offset, wire)) return -1;
    }
    if (!found) return -1;
    *state = parsed;
    return 0;
}
