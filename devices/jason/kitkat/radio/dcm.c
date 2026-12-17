/* Wire definitions pinned in ims-data-sources.json: SDM660 DCM service0x302.
 * This implements only a control subset, not the DSI/rmnet/SIP data backend. */
#include "dcm.h"
#include <arpa/inet.h>
#include <string.h>
#define MALFORMED 1
#define INVALID_ARGUMENT 48
#define NOT_SUPPORTED 94
static uint32_t get32(const unsigned char *p)
{ return jq_u16(p) | ((uint32_t)jq_u16(p + 2) << 16); }
static void put16(unsigned char *p, unsigned v)
{ p[0] = v; p[1] = v >> 8; }
static int optional32(const struct jq_reply *r, unsigned tag, unsigned *known,
                       unsigned *value)
{
    size_t n; const unsigned char *p = jq_tlv(r, tag, &n);
    if (!p) return 0;
    if (n != 4) return -1;
    *known = 1; *value = get32(p); return 0;
}
static unsigned decode(const struct jq_reply *r, struct jdc_event *e)
{
    size_t n; const unsigned char *p;
    if (e->message == 0x20) {
        p = jq_tlv(r, 1, &n);
        if (!p || n < 17 || p[0] > 100 || n != 17u + p[0]) return MALFORMED;
        /* A variable string inside this aggregate has a one-byte length;
         * four enum/int32 fields follow it on the wire, without C padding. */
        e->ims_apn = p[0] == 3 && !memcmp(p + 1, "ims", 3);
        p += 1 + p[0];
        e->apn_type = get32(p); e->rat = get32(p + 4); e->family = get32(p + 8);
        e->profile = get32(p + 12); e->profile_default = e->profile == UINT32_MAX;
        if (e->apn_type > 5 || e->rat > 3 || e->family > 1 ||
            (!e->profile_default && e->profile > 255)) return INVALID_ARGUMENT;
        if (optional32(r, 0x10, &e->has_sequence, &e->sequence) ||
            optional32(r, 0x11, &e->has_subscription, &e->subscription) ||
            optional32(r, 0x12, &e->has_slot, &e->slot) ||
            optional32(r, 0x13, &e->has_instance, &e->instance)) return MALFORMED;
        p = jq_tlv(r, 0x10, &n);
        if (p && n != 4) return MALFORMED;
        if ((e->has_instance && e->instance != UINT32_MAX && e->instance > 2) ||
            (e->has_subscription && e->subscription > 2) ||
            (e->has_slot && e->slot > 2)) return INVALID_ARGUMENT;
        e->activation = 1;
        /* The metadata decoder cannot acquire a bearer. The production
         * runtime upgrades only its explicitly supported shared-owner path. */
        return NOT_SUPPORTED;
    }
    if (e->message == 0x34) {
        p = jq_tlv(r, 1, &n);
        if (!p || n != 8) return MALFORMED;
        e->service_mask = get32(p) | ((uint64_t)get32(p + 4) << 32);
        e->has_service_mask = 1;
        /* Notification of modem enabled services, not an instruction to
         * enable IMS. Record only the defined CM/UCE bits. */
        return e->service_mask & ~UINT64_C(3) ? NOT_SUPPORTED : 0;
    }
    if (e->message == 0x21) {
        p = jq_tlv(r, 1, &n);
        if (!p || n != 1) return MALFORMED;
        e->has_pdp_id = 1; e->pdp_id = p[0];
        if (optional32(r, 0x10, &e->has_instance, &e->instance)) return MALFORMED;
        if (e->has_instance && e->instance != UINT32_MAX && e->instance > 2)
            return INVALID_ARGUMENT;
        return NOT_SUPPORTED;
    }
    if (e->message == 0x23) {
        p = jq_tlv(r, 1, &n);
        /* IDL aggregate: uint16 port, int32 family, byte length, bytes.
         * Keep only metadata; accepting a link address would also require
         * a consuming data backend, so do not acknowledge it as installed. */
        if (!p || n < 7 || p[6] > 40 || n != 7u + p[6]) return MALFORMED;
        e->link_family = get32(p + 2);
        if (e->link_family > 1) return INVALID_ARGUMENT;
        e->link_address = 1; e->link_bytes = p[6];
        e->link_port_present = jq_u16(p) != 0;
        return NOT_SUPPORTED;
    }
    if (e->message == 0x2e) {
        p = jq_tlv(r, 0x10, &n);
        if (p && (n != 1 || *p > 1)) return MALFORMED;
        e->has_bt_request = p != NULL; e->bt_request = p ? *p : 0;
        if (optional32(r, 0x11, &e->has_instance, &e->instance)) return MALFORMED;
        if (e->has_instance && e->instance != UINT32_MAX && e->instance > 2)
            return INVALID_ARGUMENT;
        e->app_state = 1;
        return e->bt_request ? NOT_SUPPORTED : 0; /* No Bluetooth provider. */
    }
    return NOT_SUPPORTED;
}
size_t jdc_response(const unsigned char *data, size_t length,
                    unsigned char *response, size_t capacity, struct jdc_event *event)
{
    struct jq_reply request;
    size_t out = 14;
    if (event) memset(event, 0, sizeof(*event));
    if (!response || !event || capacity < 21 || jq_validate_request(data, length)) return 0;
    memset(&request, 0, sizeof(request));
    memcpy(request.bytes, data, length); request.size = length;
    event->message = jq_u16(data + 3);
    event->error = decode(&request, event);
    /* Unknown mandatory TLVs cannot silently succeed. Unknown optional
     * TLVs remain forward compatible; duplicates were rejected above. */
    for (size_t i = 7; i < length; i += 3 + jq_u16(data + i + 1))
        if ((event->message == 0x20 || event->message == 0x21 || event->message == 0x23 ||
             event->message == 0x34 || event->message == 0x2e) &&
            data[i] < 0x10 && !(data[i] == 1 &&
            (event->message == 0x20 || event->message == 0x21 ||
             event->message == 0x23 || event->message == 0x34)))
            event->error = MALFORMED;
    memset(response, 0, capacity);
    response[0] = 2; memcpy(response + 1, data + 1, 4);
    response[7] = 2; response[8] = 4;
    put16(response + 10, event->error ? 1 : 0); put16(response + 12, event->error);
    if (event->message == 0x20 && event->has_sequence) {
        if (event->has_instance && capacity < 28) return 0;
        response[14] = 0x11; response[15] = 4;
        for (unsigned i = 0; i < 4; ++i) response[17 + i] = event->sequence >> (8 * i);
        out = 21;
        if (event->has_instance) {
            response[21] = 0x12; response[22] = 4;
            for (unsigned i = 0; i < 4; ++i) response[24 + i] = event->instance >> (8 * i);
            out = 28;
        }
    }
    if (!event->error && event->message == 0x2e && event->has_instance) {
        response[14] = 0x10; response[15] = 4;
        for (unsigned i = 0; i < 4; ++i) response[17 + i] = event->instance >> (8 * i);
        out = 21;
    }
    put16(response + 5, out - 7);
    return out;
}
size_t jdc_control_response(const unsigned char *data, size_t length,
                            unsigned char *response, size_t capacity,
                            struct jdc_event *event, struct jdc_control *control)
{
    size_t out = jdc_response(data, length, response, capacity, event);
    if (out && control && !event->error && event->message == 0x2e && event->app_state)
        control->bt_subscribed = 0;
    if (!out || !control || event->error != NOT_SUPPORTED) return out;
    /* Revalidate known fields with the original strict decoder. Unsupported
     * mandatory fields must never get upgraded to an accepted operation. */
    if (event->message == 0x23 && event->link_address) {
        struct jq_reply r; size_t n; char text[41]; unsigned char address[16] = {0};
        memcpy(r.bytes, data, length); r.size = length;
        const unsigned char *p = jq_tlv(&r, 1, &n);
        if (!p || !p[6] || !event->link_port_present || memchr(p + 7, 0, p[6])) return out;
        memcpy(text, p + 7, p[6]); text[p[6]] = 0;
        int family = event->link_family ? AF_INET6 : AF_INET;
        if (inet_pton(family, text, address) != 1) return out;
        /* This target path supports a modem IPv6 link-local peer only.
         * Recording it is not address assignment or evidence of reachability. */
        if (!event->link_family || address[0] != 0xfe || (address[1] & 0xc0) != 0x80) return out;
        control->peer_valid = 1; control->peer_family = event->link_family;
        control->peer_port = jq_u16(p); memcpy(control->peer_address, address, 16);
        event->link_recorded = 1;
    } else if (event->message == 0x2e && event->app_state && event->bt_request) {
        control->bt_subscribed = 1;
        control->has_instance = event->has_instance; control->instance = event->instance;
        event->bt_failure_report = 1;
        if (event->has_instance) {
            response[14] = 0x10; response[15] = 4;
            for (unsigned i = 0; i < 4; ++i) response[17 + i] = event->instance >> (8 * i);
            out = 21; put16(response + 5, out - 7);
        }
    } else return out;
    /* Accept actual peer storage/event subscription only. Bluetooth hardware
     * unavailability is reported by an explicit BT_FAILURE indication. */
    event->error = 0; memset(response + 10, 0, 4);
    return out;
}
size_t jdc_bt_failure(const struct jdc_control *control, unsigned char *out, size_t capacity)
{
    size_t n = control && control->has_instance ? 21 : 14;
    if (!control || !control->bt_subscribed || !out || capacity < n) return 0;
    memset(out, 0, n); out[0] = 4; put16(out + 3, 0x2f); put16(out + 5, n - 7);
    out[7] = 0x10; out[8] = 4; out[10] = 2; /* IMS_DCM_BT_FAILURE */
    if (control->has_instance) {
        out[14] = 0x11; out[15] = 4;
        for (unsigned i = 0; i < 4; ++i) out[17 + i] = control->instance >> (8 * i);
    }
    return n;
}

static void packet_header(unsigned char *out, unsigned type, unsigned message)
{
    memset(out, 0, 7);
    out[0] = type;
    put16(out + 3, message);
}

static size_t response_prefix(const unsigned char *request, size_t request_size,
                              unsigned message, unsigned char *out,
                              size_t capacity)
{
    if (!out || capacity < 14 || jq_validate_request(request, request_size) ||
        jq_u16(request + 3) != message) return 0;
    packet_header(out, 2, message);
    memcpy(out + 1, request + 1, 4);
    out[7] = 2; put16(out + 8, 4);
    return 14;
}

static void put_result(unsigned char *out, unsigned error)
{
    put16(out + 10, error ? 1 : 0);
    put16(out + 12, error);
}

static size_t add_u8(unsigned char *out, size_t at, unsigned tag, unsigned value)
{
    out[at] = tag; put16(out + at + 1, 1); out[at + 3] = value;
    return at + 4;
}

static size_t add_u32(unsigned char *out, size_t at, unsigned tag, unsigned value)
{
    out[at] = tag; put16(out + at + 1, 4);
    for (unsigned i = 0; i < 4; ++i) out[at + 3 + i] = value >> (8 * i);
    return at + 7;
}

size_t jdc_pdp_activate_reply(const unsigned char *request, size_t request_size,
                             const struct jdc_event *event, unsigned error,
                             unsigned char *out, size_t capacity)
{
    size_t needed = 14 + (error ? 0 : 4) +
        (event && event->has_sequence ? 7 : 0) +
        (event && event->has_instance ? 7 : 0);
    size_t at;
    if (needed > capacity) return 0;
    at = response_prefix(request, request_size, 0x20, out, capacity);
    if (!event || event->message != 0x20 || !event->activation || !at) return 0;
    put_result(out, error);
    if (!error) at = add_u8(out, at, 0x10, 1); /* DCM PDP ID backed by CID1. */
    if (event->has_sequence) at = add_u32(out, at, 0x11, event->sequence);
    if (event->has_instance) at = add_u32(out, at, 0x12, event->instance);
    if (at > capacity || at - 7 > UINT16_MAX) return 0;
    put16(out + 5, at - 7);
    return at;
}

size_t jdc_pdp_deactivate_reply(const unsigned char *request, size_t request_size,
                               const struct jdc_event *event, unsigned error,
                               unsigned char *out, size_t capacity)
{
    size_t needed = 14 + (error ? 0 : 4) +
        (event && event->has_instance ? 7 : 0);
    size_t at;
    if (needed > capacity) return 0;
    at = response_prefix(request, request_size, 0x21, out, capacity);
    if (!event || event->message != 0x21 || !event->has_pdp_id || !at) return 0;
    put_result(out, error);
    if (!error) at = add_u8(out, at, 0x10, event->pdp_id);
    if (event->has_instance) at = add_u32(out, at, 0x11, event->instance);
    if (at > capacity || at - 7 > UINT16_MAX) return 0;
    put16(out + 5, at - 7);
    return at;
}

size_t jdc_pdp_activate_indication(const struct jdc_event *event, unsigned error,
                                  unsigned pdp_id, const char *address,
                                  unsigned char *out, size_t capacity)
{
    size_t at = 7, address_length, needed;
    const char *end;
    char address_text[INET6_ADDRSTRLEN];
    unsigned char parsed_address[16];
    if (!event || !event->activation || !out || capacity < 14) return 0;
    needed = 14 + 4 + (event->has_sequence ? 7 : 0) +
        (event->has_instance ? 7 : 0);
    if (!error) {
        if (!address || strnlen(address, 80) >= 80 || !(end = strchr(address, '/')) ||
            end == address || end[1] != '1' || end[2] != '2' || end[3] != '8' || end[4])
            return 0;
        address_length = (size_t)(end - address);
        if (!address_length || address_length >= sizeof(address_text)) return 0;
        memcpy(address_text, address, address_length);
        address_text[address_length] = 0;
        if (inet_pton(AF_INET6, address_text, parsed_address) != 1) return 0;
        needed += 8 + address_length;
    }
    if (needed > capacity) return 0;
    packet_header(out, 4, 0x20);
    out[at] = 2; put16(out + at + 1, 4);
    put16(out + at + 3, error ? 1 : 0); put16(out + at + 5, error);
    at += 7;
    at = add_u8(out, at, 1, error ? 0 : pdp_id);
    if (event->has_sequence) at = add_u32(out, at, 0x10, event->sequence);
    if (!error) {
        /* Address was bounded and checked before touching the output buffer. */
        out[at] = 0x11; put16(out + at + 1, 5 + (unsigned)address_length);
        /* ims data path currently returns IPv6 only (family enum 1). */
        out[at + 3] = 1;
        out[at + 4] = out[at + 5] = out[at + 6] = 0;
        out[at + 7] = (unsigned char)address_length;
        memcpy(out + at + 8, address, address_length);
        at += 8 + address_length;
    }
    if (event->has_instance) at = add_u32(out, at, 0x12, event->instance);
    if (at > capacity || at - 7 > UINT16_MAX) return 0;
    put16(out + 5, at - 7);
    return at;
}

