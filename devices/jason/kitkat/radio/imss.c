/* SDM660 ims-ship IMSS v1 service0x12: bind this client to primary, read
 * service-enable config0x90, or set only the IMS-enable field and verify it.
 * No provisioning, identity, unrelated setting writes or blind retries.
 * GET and SET config TLV numbers differ; do not reuse these for a setter.
 */
#include "imss.h"
#include "qmi.h"
#include <string.h>

static int exchange(struct jq_link *link, unsigned message,
                    const unsigned char *data, size_t size,
                    struct jq_reply *reply, struct jis_error *error)
{
    const unsigned char *p; size_t n;
    error->message = message; error->result = error->code = 65535;
    if (jq_link_exchange(link, message, data, size, reply, NULL, NULL)) return -1;
    p = jq_tlv(reply, 2, &n);
    if (!p || n != 4) return -1;
    error->result = jq_u16(p); error->code = jq_u16(p + 2);
    return error->result || error->code ? -1 : 0;
}
static int flag(const struct jq_reply *reply, unsigned tag, struct jis_flag *out)
{
    size_t n; const unsigned char *p = jq_tlv(reply, tag, &n);
    if (!p) return 0;
    if (n != 1 || p[0] > 1) return -1;
    out->known = 1; out->value = p[0]; return 0;
}
static int read_config(struct jq_link *link, struct jis_status *status,
                       struct jis_error *error)
{
    struct jq_reply reply;
    size_t mask_size;
    const unsigned char *mask;
    memset(status, 0, sizeof(*status));
    if (exchange(link, 0x90, NULL, 0, &reply, error)) return -1;
    if (flag(&reply, 0x11, &status->volte) ||
        flag(&reply, 0x13, &status->mobile_data) ||
        flag(&reply, 0x15, &status->wifi_calling) ||
        flag(&reply, 0x19, &status->ims) ||
        flag(&reply, 0x1b, &status->sms)) return -1;
    /* Optional OMA-DM service mask. It is independent of the local flags
     * above and does not participate in the IMS-enable write guard. */
    mask = jq_tlv(&reply, 0x14, &mask_size);
    if (mask && mask_size == 8) {
        for (unsigned i = 0; i < 8; ++i)
            status->network_service_mask |= (uint64_t)mask[i] << (i * 8);
        status->network_service_mask_known = 1;
    }
    return 0;
}
static int complete_config(const struct jis_status *status)
{
    return status->volte.known && status->mobile_data.known &&
        status->wifi_calling.known && status->ims.known && status->sms.known;
}
static int same_non_ims_config(const struct jis_status *a,
                               const struct jis_status *b)
{
    return !memcmp(&a->volte, &b->volte, sizeof(a->volte)) &&
        !memcmp(&a->mobile_data, &b->mobile_data, sizeof(a->mobile_data)) &&
        !memcmp(&a->wifi_calling, &b->wifi_calling, sizeof(a->wifi_calling)) &&
        !memcmp(&a->sms, &b->sms, sizeof(a->sms));
}
int jis_read(struct jis_status *out, struct jis_error *error)
{
    struct jq_link link = {.fd = -1};
    struct jq_reply reply;
    struct jis_status status;
    /* Unlike IMSA0x33's optional TLV0x10, IMSS0x98 uses mandatory TLV1.
     * Subscription0 is logical primary, not a physical UIM slot. */
    const unsigned char primary[] = {1,4,0,0,0,0,0};
    int rc = -1;
    if (!out || !error) return -1;
    memset(&status, 0, sizeof(status));
    memset(out, 0, sizeof(*out));
    error->message = 0; error->result = error->code = 65535;
    if (jq_link_open(0x12, &link)) return -1;
    if (exchange(&link, 0x98, primary, sizeof(primary), &reply, error) ||
        read_config(&link, &status, error)) goto done;
    *out = status; rc = 0;
done:
    jq_link_close(&link); return rc;
}

int jis_set_ims_enabled(unsigned enabled, struct jis_error *error)
{
    struct jq_link link = {.fd = -1};
    struct jq_reply reply;
    struct jis_status before, after;
    struct jis_error local_error;
    const unsigned char primary[] = {1,4,0,0,0,0,0};
    unsigned char set_ims[] = {0x18,1,0,0};
    int rc = -1;
    if (!error) error = &local_error;
    if (enabled > 1) return -1;
    error->message = 0; error->result = error->code = 65535;
    if (jq_link_open(0x12, &link)) return -1;
    if (exchange(&link, 0x98, primary, sizeof(primary), &reply, error) ||
        read_config(&link, &before, error) || !complete_config(&before)) goto done;
    set_ims[3] = (unsigned char)enabled;
    /* QCRIL's IMS registration-state request maps REGISTERED to IMS=1 and
     * NOT_REGISTERED to IMS=0 via IMSS SET 0x8f/TLV0x18. */
    if (exchange(&link, 0x8f, set_ims, sizeof(set_ims), &reply, error) ||
        read_config(&link, &after, error) || !complete_config(&after)) goto done;
    if (after.ims.value != enabled || !same_non_ims_config(&before, &after))
        goto done;
    rc = 0;
done:
    jq_link_close(&link);
    return rc;
}
