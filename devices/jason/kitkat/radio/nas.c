#include "nas.h"
#include <string.h>

static uint64_t read_u64(const unsigned char *p)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i) value |= (uint64_t)p[i] << (i * 8);
    return value;
}

int jn_parse_ims_pref(const struct jq_reply *reply, struct jn_ims_pref *out)
{
    const unsigned char *p;
    size_t n;
    struct jn_ims_pref parsed;
    if (!reply || !out || jq_validate(reply->bytes, reply->size, 0x73)) return -1;
    memset(&parsed, 0, sizeof(parsed));
    p = jq_tlv(reply, 0x10, &n);
    if (p) {
        /* NAS IDL: sys_mode:u8, IMS preferred call type mask:u64. */
        if (n != 9) return -1;
        parsed.known = 1;
        parsed.sys_mode = p[0];
        parsed.call_types = read_u64(p + 1);
    }
    *out = parsed;
    return 0;
}

int jn_read_ims_pref(struct jn_ims_pref *out)
{
    struct jq_reply reply;
    if (!out || jq_query(3, 0x73, NULL, 0, &reply)) return -1;
    return jn_parse_ims_pref(&reply, out);
}

int jn_parse_lte_service(const struct jq_reply *reply, struct jn_lte_service *out)
{
    const unsigned char *p;
    size_t n;
    struct jn_lte_service parsed = {-1, -1, -1, -1};
    if (!reply || !out || jq_validate(reply->bytes, reply->size, 0x4d)) return -1;
    p = jq_tlv(reply, 0x14, &n);
    if (p) {
        /* Service status, true service status and preferred data path. */
        if (n != 3) return -1;
        parsed.status = p[0];
        parsed.true_status = p[1];
    }
    p = jq_tlv(reply, 0x29, &n);
    if (p) {
        if (n != 1 || p[0] > 1) return -1;
        parsed.ims_voice_support = p[0];
    }
    p = jq_tlv(reply, 0x2a, &n);
    if (p) {
        if (n != 4 || p[0] > 3 || p[1] || p[2] || p[3]) return -1;
        parsed.voice_domain = p[0];
    }
    *out = parsed;
    return 0;
}

int jn_read_lte_service(struct jn_lte_service *out)
{
    struct jq_reply reply;
    if (!out || jq_query(3, 0x4d, NULL, 0, &reply)) return -1;
    return jn_parse_lte_service(&reply, out);
}

/* QMI NAS System Selection Preference; only modify the RAT policy. */
enum {
    NAS_SERVICE = 3,
    NAS_SET_SYSTEM_SELECTION = 0x0033,
    NAS_GET_SYSTEM_SELECTION = 0x0034,
    NAS_MODE_PREF = 0x11,
    NAS_CHANGE_DURATION = 0x17,
    NAS_GSM_WCDMA_ORDER = 0x19,
    NAS_RAT_GSM = 0x04,
    NAS_RAT_WCDMA = 0x08,
    NAS_RAT_LTE = 0x10
};

static const struct {
    enum jn_network_mode mode;
    unsigned rats;
} network_modes[] = {
    { JN_NETWORK_WCDMA_PREFERRED, NAS_RAT_GSM | NAS_RAT_WCDMA },
    { JN_NETWORK_GSM_ONLY, NAS_RAT_GSM },
    { JN_NETWORK_LTE_GSM_WCDMA, NAS_RAT_LTE | NAS_RAT_GSM | NAS_RAT_WCDMA }
};

int jn_read_network_mode(enum jn_network_mode *out)
{
    struct jq_reply reply;
    const unsigned char *p;
    size_t n;
    if (!out || jq_query(NAS_SERVICE, NAS_GET_SYSTEM_SELECTION, NULL, 0, &reply) ||
        jq_validate(reply.bytes, reply.size, NAS_GET_SYSTEM_SELECTION)) return -1;
    p = jq_tlv(&reply, NAS_MODE_PREF, &n);
    if (!p || n != 2) return -1;
    for (size_t i = 0; i < sizeof(network_modes) / sizeof(network_modes[0]); ++i) {
        if (jq_u16(p) == network_modes[i].rats) {
            *out = network_modes[i].mode;
            return 0;
        }
    }
    return -1;
}

int jn_set_network_mode(enum jn_network_mode mode)
{
    struct jq_reply reply;
    enum jn_network_mode readback;
    unsigned rats = 0;
    unsigned char payload[] = {
        NAS_MODE_PREF, 2, 0, 0, 0,
        NAS_CHANGE_DURATION, 1, 0, 0, /* Until the next modem power cycle. */
        NAS_GSM_WCDMA_ORDER, 4, 0, 2, 0, 0, 0 /* WCDMA before GSM. */
    };
    for (size_t i = 0; i < sizeof(network_modes) / sizeof(network_modes[0]); ++i) {
        if (network_modes[i].mode == mode) rats = network_modes[i].rats;
    }
    if (!rats) return -1;
    payload[3] = (unsigned char)rats;
    payload[4] = (unsigned char)(rats >> 8);
    if (jq_query(NAS_SERVICE, NAS_SET_SYSTEM_SELECTION, payload,
                 mode == JN_NETWORK_WCDMA_PREFERRED ? sizeof(payload) : 9, &reply) ||
        jq_validate(reply.bytes, reply.size, NAS_SET_SYSTEM_SELECTION)) return -1;
    if (jn_read_network_mode(&readback) || readback != mode) return -1;
    return 0;
}
