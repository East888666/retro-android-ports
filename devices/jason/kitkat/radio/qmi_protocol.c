/* libqmi data/qmi-service-{dms,nas,uim}.json wire formats, saved in the
 * 2026-12-05 diagnostic references. No QMUX envelope on MSM IPC sockets.
 */
#include "qmi.h"
#include <stdio.h>
#include <string.h>

unsigned jq_u16(const unsigned char *p) { return p[0] | ((unsigned)p[1] << 8); }

static int validate_frame(const unsigned char *p, size_t n, unsigned flags,
                          unsigned transaction, unsigned message, int need_result)
{
    size_t i = 7;
    unsigned result = 0;
    unsigned char seen[256] = {0};
    if (n < 7 || n > sizeof(((struct jq_reply *)0)->bytes) || p[0] != flags ||
        jq_u16(p + 1) != transaction || jq_u16(p + 3) != message ||
        jq_u16(p + 5) != n - 7) return -1;
    while (i < n) {
        unsigned type, length;
        if (n - i < 3) return -1;
        type = p[i]; length = jq_u16(p + i + 1); i += 3;
        if (seen[type]++ || length > n - i) return -1;
        if (need_result && type == 2) {
            if (length != 4 || jq_u16(p + i) > 1 ||
                (!!jq_u16(p + i) != !!jq_u16(p + i + 2))) return -1;
            result = 1;
        }
        i += length;
    }
    return !need_result || result ? 0 : -1;
}
int jq_validate_reply(const unsigned char *p, size_t n, unsigned message, unsigned transaction)
{ return validate_frame(p, n, 2, transaction, message, 1); }
int jq_validate_result(const unsigned char *p, size_t n, unsigned message)
{ return jq_validate_reply(p, n, message, 1); }
int jq_validate_indication(const unsigned char *p, size_t n)
{
    /* Qualcomm PDC indications may echo the request transaction ID. The
     * control flag identifies an indication; validate its structure without
     * assuming that its transaction field is zero. */
    if (!p || n < 7) return -1;
    return validate_frame(p, n, 4, jq_u16(p + 1), jq_u16(p + 3), 0);
}
int jq_validate_request(const unsigned char *p, size_t n)
{ return p && n >= 7 ? validate_frame(p, n, 0, jq_u16(p + 1), jq_u16(p + 3), 0) : -1; }

int jq_validate(const unsigned char *p, size_t n, unsigned message)
{
    size_t i = 7;
    if (jq_validate_result(p, n, message)) return -1;
    while (i < n) {
        unsigned tag = p[i], length = jq_u16(p + i + 1);
        i += 3;
        if (tag == 2) return jq_u16(p + i) ? -1 : 0;
        i += length;
    }
    return -1;
}

const unsigned char *jq_tlv(const struct jq_reply *r, unsigned type, size_t *size)
{
    size_t i = 7;
    *size = 0;
    if (r->size > sizeof(r->bytes) || r->size < 7) return NULL;
    while (i < r->size) {
        unsigned tag, length;
        if (r->size - i < 3) return NULL;
        tag = r->bytes[i]; length = jq_u16(r->bytes + i + 1); i += 3;
        if (length > r->size - i) return NULL;
        if (tag == type) { *size = length; return r->bytes + i; }
        i += length;
    }
    return NULL;
}

int jq_sim_parse(const struct jq_reply *r, struct jq_sim *sim)
{
    const unsigned char *p;
    struct jq_sim candidate;
    size_t n, i = 9;
    unsigned matches = 0, primary, cards, present = 0, present_slot = 0, present_upin = 0;
    p = jq_tlv(r, 0x10, &n);
    if (!p || n < 9 || p[8] > 8) return -1;
    primary = jq_u16(p); cards = p[8];
    memset(sim, 0, sizeof(*sim)); sim->primary = primary;
    for (unsigned card = 0; card < cards; ++card) {
        unsigned state, upin, apps;
        if (n - i < 6) return -1;
        state = p[i]; upin = p[i + 1]; apps = p[i + 5]; i += 6;
        if (state > 2 || apps > 8) return -1;
        if (state == 1) { ++present; present_slot = card + 1; present_upin = upin; }
        for (unsigned app = 0; app < apps; ++app) {
            unsigned type, appstate, aid;
            if (n - i < 7) return -1;
            type = p[i]; appstate = p[i + 1]; aid = p[i + 6]; i += 7;
            if (aid > 32 || n - i < aid + 7) return -1;
            /* Prefer the actual primary-GW binding. If absent, only one
             * present SIM/USIM application may be selected. */
            if (state == 1 && (type == 1 || type == 2) &&
                (primary == 0xffff || primary == ((card << 8) | app))) {
                memset(&candidate, 0, sizeof(candidate));
                candidate.primary = primary; candidate.slot = card + 1;
                candidate.app = app; candidate.card = state;
                candidate.app_type = type; candidate.app_state = appstate;
                candidate.upin = upin; candidate.aid_size = aid;
                memcpy(candidate.aid, p + i, aid);
                candidate.pin1_replaced = p[i + aid];
                candidate.pin1 = p[i + aid + 1]; candidate.pin2 = p[i + aid + 4];
                *sim = candidate; ++matches;
            }
            i += aid + 7;
        }
    }
    if (i != n || matches > 1 || (primary != 0xffff && matches != 1)) return -1;
    if (!matches && primary == 0xffff && present == 1) {
        sim->slot = present_slot; sim->card = 1; sim->upin = present_upin;
    } else if (!matches && present > 1) return -1;
    return 0;
}

int jq_network_parse(const struct jq_reply *r, struct jq_network *net)
{
    const unsigned char *p, *pcs;
    size_t n, z;
    unsigned mcc, mnc;
    memset(net, 0, sizeof(*net)); net->roaming = 0xff;
    p = jq_tlv(r, 1, &n);
    if (!p || n < 5 || n != 5u + p[4] || p[0] > 4) return -1;
    net->registration = p[0]; net->cs = p[1]; net->ps = p[2];
    /* This narrow bridge reports GSM/UMTS/LTE only, no guessed CDMA RAT. */
    for (unsigned i = 0; i < p[4]; ++i) {
        unsigned radio = p[5 + i];
        if (radio == 8) net->technology = 14;
        else if (radio == 5 && net->technology != 14) net->technology = 3;
        else if (radio == 4 && !net->technology) net->technology = 16;
    }
    p = jq_tlv(r, 0x10, &n);
    if (p) { if (n != 1 || p[0] > 1) return -1; net->roaming = p[0]; }
    p = jq_tlv(r, 0x12, &n);
    if (!p) return 0;
    if (n < 5 || n != 5u + p[4] || p[4] >= sizeof(net->name)) return -1;
    mcc = jq_u16(p); mnc = jq_u16(p + 2);
    if (mcc > 999 || mnc > 999) return -1;
    pcs = jq_tlv(r, 0x27, &z);
    if (pcs && (z != 5 || jq_u16(pcs) != mcc || jq_u16(pcs + 2) != mnc || pcs[4] > 1 || (!pcs[4] && mnc >= 100))) return -1;
    /* Preserve unknown MNC length rather than inventing a leading zero. */
    if (pcs || mnc >= 100)
        snprintf(net->numeric, sizeof(net->numeric), pcs && !pcs[4] ? "%03u%02u" : "%03u%03u", mcc, mnc);
    for (unsigned i = 0; i < p[4]; ++i) {
        if (p[5 + i] < 0x20 || p[5 + i] > 0x7e) break;
        net->name[i] = p[5 + i];
    }
    return 0;
}
