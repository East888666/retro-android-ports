/* Explicit normal-registration control for SDM660 ims-ship IMSS v1.
 * SET 0x8f/TLV0x18 is IMS enable; GET 0x90/TLV0x19 is its readback.
 * No donor socket emulation, alternate RIL, test-mode toggle or NV write API.
 * Protocol provenance is pinned in ims-data-sources.json. */
#include "ims_control.h"
#include <stdio.h>
#include <string.h>

static void imsa_ind(const struct jq_reply *r, void *opaque)
{
    struct jic_session *s = opaque;
    unsigned message = jq_u16(r->bytes + 3);
    if (message == 0x23 || message == 0x24 || message == 0x26 ||
        message == 0x35 || message == 0x38 || message == 0x39) {
        ++s->imsa_indications;
        printf("IMS control IMSA indication=0x%04x (payload withheld)\n", message);
    }
}
static void imss_ind(const struct jq_reply *r, void *opaque)
{
    struct jic_session *s = opaque;
    if (jq_u16(r->bytes + 3) == 0x91) ++s->imss_indications;
}
static int exchange(struct jic_session *s, struct jq_link *link, unsigned message,
                    const unsigned char *data, size_t length, struct jq_reply *r)
{
    const unsigned char *p; size_t n;
    s->last_service = link->service; s->last_message = message;
    s->last_result = s->last_error = 65535;
    if (jq_link_exchange(link, message, data, length, r,
                         link == &s->imsa ? imsa_ind : imss_ind, s)) return -1;
    p = jq_tlv(r, 2, &n);
    if (!p || n != 4) return -1;
    s->last_result = jq_u16(p); s->last_error = jq_u16(p + 2);
    return s->last_result || s->last_error ? -1 : 0;
}
static int flag(const struct jq_reply *r, unsigned tag, struct jis_flag *f)
{
    size_t n; const unsigned char *p = jq_tlv(r, tag, &n);
    if (!p) return 0;
    if (n != 1 || p[0] > 1) return -1;
    f->known = 1; f->value = p[0]; return 0;
}
static int settings(struct jic_session *s, struct jis_status *out)
{
    struct jq_reply r;
    memset(out, 0, sizeof(*out));
    if (exchange(s, &s->imss, 0x90, NULL, 0, &r)) return -1;
    return flag(&r, 0x11, &out->volte) || flag(&r, 0x13, &out->mobile_data) ||
        flag(&r, 0x15, &out->wifi_calling) || flag(&r, 0x19, &out->ims) ||
        flag(&r, 0x1b, &out->sms) ? -1 : 0;
}
static int same_services(const struct jis_status *a, const struct jis_status *b)
{
    return !memcmp(&a->volte, &b->volte, sizeof(a->volte)) &&
        !memcmp(&a->mobile_data, &b->mobile_data, sizeof(a->mobile_data)) &&
        !memcmp(&a->wifi_calling, &b->wifi_calling, sizeof(a->wifi_calling)) &&
        !memcmp(&a->sms, &b->sms, sizeof(a->sms));
}
void jic_init(struct jic_session *s)
{
    memset(s, 0, sizeof(*s)); s->imsa.fd = s->imss.fd = -1;
}
int jic_sample(struct jic_session *s)
{
    struct jq_reply r;
    const unsigned char *p; size_t n;
    unsigned registration, connected;
    if (!s || !s->opened || exchange(s, &s->imsa, 0x20, NULL, 0, &r)) return -1;
    p = jq_tlv(&r, 0x12, &n);
    if (p) {
        if (n != 4 || p[1] || p[2] || p[3] || p[0] > 3) return -1;
        registration = p[0];
    } else {
        p = jq_tlv(&r, 0x10, &n);
        if (!p || n != 1 || p[0] > 1) return -1;
        registration = p[0] ? 2 : 0;
    }
    s->registration_known = 1; s->registration = registration;
    if (exchange(s, &s->imsa, 0x28, NULL, 0, &r)) return -1;
    p = jq_tlv(&r, 0x10, &n);
    if (!p || n != 1 || p[0] > 1) return -1;
    connected = p[0]; s->pdp_known = 1; s->pdp = connected;
    printf("IMS control actual IMSA registration=%u PDP=%u\n", registration, connected);
    return 0;
}
int jic_open(struct jic_session *s)
{
    struct jq_reply r;
    const unsigned char *p; size_t n;
    static const unsigned char imsa_primary[] = {0x10,4,0,0,0,0,0};
    static const unsigned char imss_primary[] = {1,4,0,0,0,0,0};
    static const unsigned char indications[] = {
        0x10,1,0,1, 0x11,1,0,1, 0x13,1,0,1
    };
    if (!s || s->opened || s->imsa.fd >= 0 || s->imss.fd >= 0 || s->attempted) return -1;
    if (jq_link_open(0x21, &s->imsa) || jq_link_open(0x12, &s->imss) ||
        exchange(s, &s->imsa, 0x33, imsa_primary, sizeof(imsa_primary), &r) ||
        exchange(s, &s->imsa, 0x34, NULL, 0, &r)) return -1;
    p = jq_tlv(&r, 0x10, &n);
    if (!p || n != 4 || p[0] || p[1] || p[2] || p[3]) return -1;
    if (exchange(s, &s->imss, 0x98, imss_primary, sizeof(imss_primary), &r) ||
        exchange(s, &s->imsa, 0x22, indications, sizeof(indications), &r) ||
        settings(s, &s->before)) return -1;
    /* Restart only a known enabled normal-registration gate. Do not change
     * provisioning, Wi-Fi calling, VT, APN, bands or the voice-domain setting. */
    if (!s->before.ims.known || !s->before.ims.value ||
        !s->before.volte.known || !s->before.volte.value ||
        !s->before.mobile_data.known || !s->before.mobile_data.value ||
        !s->before.wifi_calling.known || !s->before.sms.known) return -1;
    /* Do not require deprecated GET_REG_MGR_CONFIG0x26: this target returns
     * error3 for it. GET0x90 and SET0x8f describe normal registration directly. */
    printf("IMS control primary clients bound; IMS=%u VoLTE=%u data=%u\n",
           s->before.ims.value, s->before.volte.value, s->before.mobile_data.value);
    s->opened = 1;
    if (jic_sample(s) || s->registration != 0 || s->pdp != 0) return -1;
    return 0; /* Do not interrupt an active or registering IMS stack. */
}
int jic_start(struct jic_session *s)
{
    struct jq_reply r;
    static const unsigned char disable[] = {0x18,1,0,0};
    static const unsigned char enable[] = {0x18,1,0,1};
    if (!s || !s->opened || s->attempted) return -1;
    s->attempted = 1; /* Never retransmit an uncertain SET. */
    /* The old implementation rewrote IMS=1 while it was already 1. That
     * confirmed configuration, but did not generate a registration edge.
     * Use the same normal-registration control as QCRIL: disable, verify,
     * then enable. Close/timeout cleanup can restore a partially applied
     * disable exactly once. */
    s->disabled = 1; /* The SET result can be lost after the modem applies it. */
    if (exchange(s, &s->imss, 0x8f, disable, sizeof(disable), &r)) return -1;
    s->accepted = 1;
    if (settings(s, &s->after) || !s->after.ims.known || s->after.ims.value ||
        !same_services(&s->after, &s->before)) return -1;
    if (exchange(s, &s->imss, 0x8f, enable, sizeof(enable), &r)) return -1;
    if (settings(s, &s->after) || !s->after.ims.known || !s->after.ims.value ||
        !same_services(&s->after, &s->before)) return -1;
    s->disabled = 0;
    s->confirmed = 1;
    return jic_sample(s);
}
int jic_restore(struct jic_session *s)
{
    struct jq_reply r;
    struct jis_status current;
    static const unsigned char enable[] = {0x18,1,0,1};
    if (!s || !s->opened || !s->disabled || s->restored) return 0;
    s->restored = 1; /* At most one restore attempt after uncertain transport. */
    if (settings(s, &current)) return -1;
    if (!current.ims.known || !same_services(&current, &s->before)) return -1;
    if (current.ims.value) { s->disabled = 0; return 0; }
    if (exchange(s, &s->imss, 0x8f, enable, sizeof(enable), &r) ||
        settings(s, &current) || !current.ims.known || !current.ims.value ||
        !same_services(&current, &s->before)) return -1;
    s->disabled = 0;
    return 0;
}
int jic_poll(struct jic_session *s)
{
    if (!s || !s->opened) return -1;
    return jq_link_poll(&s->imsa, imsa_ind, s) ||
        jq_link_poll(&s->imss, imss_ind, s) ? -1 : 0;
}
void jic_close(struct jic_session *s)
{
    if (!s) return;
    jq_link_close(&s->imsa); jq_link_close(&s->imss); s->opened = 0;
    printf("IMS control summary attempted=%u accepted=%u readback=%u restored=%u IMSA_ind=%u IMSS_ind=%u "
           "last_service=0x%02x message=0x%04x result=%u error=%u\n",
           s->attempted, s->accepted, s->confirmed, !s->disabled, s->imsa_indications,
           s->imss_indications, s->last_service, s->last_message, s->last_result, s->last_error);
}
