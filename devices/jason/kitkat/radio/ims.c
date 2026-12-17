/* Jason IMSA v1 metadata, verified against the stock ims-ship IDL.
 * Client binding is not IMS provisioning, IMS enablement or a SIP register.
 * Never log identities/URIs, error strings, messages or raw modem payloads.
 */
#include "ims.h"
#include "qmi.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#ifdef ANDROID
#include <android/log.h>
#define IMS_LOG(...) __android_log_print(ANDROID_LOG_INFO, "jason-ims", __VA_ARGS__)
#else
#define IMS_LOG(...) do { if (0) fprintf(stderr, __VA_ARGS__); } while (0)
#endif

static pthread_mutex_t ims_lock = PTHREAD_MUTEX_INITIALIZER;
static struct jq_link ims_link = {.fd = -1};
static int ims_ready;

static int exchange(unsigned message, const unsigned char *data, size_t size,
                    struct jq_reply *reply)
{
    const unsigned char *p; size_t n;
    if (jq_link_exchange(&ims_link, message, data, size, reply, NULL, NULL)) return -1;
    p = jq_tlv(reply, 2, &n);
    return !p || n != 4 || jq_u16(p) || jq_u16(p + 2) ? -1 : 0;
}
static int optional_service(const struct jq_reply *r, unsigned tag,
                            unsigned *present, unsigned *value)
{
    size_t n; const unsigned char *p = jq_tlv(r, tag, &n);
    *present = 0; *value = 0;
    if (!p) return 0;
    if (n != 4 || p[1] || p[2] || p[3] || p[0] > 2) return -1;
    *present = 1; *value = p[0]; return 0;
}
static uint64_t read_u64(const unsigned char *p)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i) value |= (uint64_t)p[i] << (8 * i);
    return value;
}
static int read_imsa_result(struct jq_link *link, unsigned message,
                            struct jq_reply *reply, unsigned *result,
                            unsigned *error)
{
    const unsigned char *p; size_t n;
    if (jq_link_exchange(link, message, NULL, 0, reply, NULL, NULL)) return -1;
    p = jq_tlv(reply, 2, &n);
    if (!p || n != 4) return -1;
    *result = jq_u16(p); *error = jq_u16(p + 2);
    return 0;
}
static int parse_block_reason(const struct jq_reply *reply, unsigned tag,
                              unsigned *known, uint64_t *mask,
                              unsigned *pdp_type, unsigned *pdp_reason,
                              unsigned *reg_reason)
{
    const unsigned char *p; size_t n;
    p = jq_tlv(reply, tag, &n);
    *known = 0;
    if (!p) return 0;
    /* IMSA failure aggregate starts with mask:u64, PDP type:u32,
     * PDP reason:u16, and registration reason:u16. Do not retain/log strings. */
    if (n < 16) return -1;
    *mask = read_u64(p);
    *pdp_type = jq_u16(p + 8) | ((unsigned)p[10] << 16) | ((unsigned)p[11] << 24);
    *pdp_reason = jq_u16(p + 12);
    *reg_reason = jq_u16(p + 14);
    *known = 1;
    return 0;
}
static int ready(void);
int ji_read_diag(struct ji_diag *out)
{
    struct jq_reply reply;
    struct ji_diag diag = {0};
    const unsigned char *p; size_t n;
    int rc = -1;
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&ims_lock);
    if (ready()) goto done;
    if (!read_imsa_result(&ims_link, 0x36, &reply,
                          &diag.active_result, &diag.active_error)) goto active_done;
    goto block_query;
active_done:
    if (!diag.active_result && !diag.active_error) {
        p = jq_tlv(&reply, 0x10, &n);
        if (p) {
            if (n != 1 || p[0] > 1) goto done;
            diag.active_primary_known = 1; diag.active_primary = p[0];
        }
    }
    diag.active_query_ok = 1;
block_query:
    if (read_imsa_result(&ims_link, 0x37, &reply,
                         &diag.block_result, &diag.block_error)) goto done;
    if (!diag.block_result && !diag.block_error) {
        if (parse_block_reason(&reply, 0x10, &diag.wwan_known,
                              &diag.wwan_mask, &diag.wwan_pdp_type,
                              &diag.wwan_pdp_reason, &diag.wwan_reg_reason) ||
            parse_block_reason(&reply, 0x11, &diag.wlan_known,
                              &diag.wlan_mask, &diag.wlan_pdp_type,
                              &diag.wlan_pdp_reason, &diag.wlan_reg_reason)) goto done;
    }
    diag.block_query_ok = 1;
    *out = diag; rc = 0;
done:
    if (rc) { ims_ready = 0; jq_link_close(&ims_link); }
    pthread_mutex_unlock(&ims_lock);
    return rc;
}
/* Caller holds ims_lock. Both diagnostics must use the bound client. */
static int ready(void)
{
    struct jq_reply r;
    const unsigned char primary[] = {0x10,4,0,0,0,0,0};
    const unsigned char *p; size_t n;
    if (!ims_ready) {
        if (ims_link.fd < 0 && jq_link_open(0x21, &ims_link)) return -1;
        /* GET_BIND alone reports primary even while registration reads fail
         * InvalidOperation(70). Explicit SET_BIND is required on this target.
         * It is per client; no SIM, band, forwarding or NV setting is written. */
        if (exchange(0x33, primary, sizeof(primary), &r) ||
            exchange(0x34, NULL, 0, &r)) return -1;
        p = jq_tlv(&r, 0x10, &n);
        if (!p || n != 4 || p[0] || p[1] || p[2] || p[3]) return -1;
        ims_ready = 1;
    }
    return 0;
}
int ji_read(struct ji_status *out)
{
    struct jq_reply r;
    struct ji_status status = {0};
    const unsigned char *p; size_t n;
    int rc = -1;
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&ims_lock);
    if (ready()) goto done;
    if (exchange(0x20, NULL, 0, &r)) goto done;
    p = jq_tlv(&r, 0x12, &n);
    if (p) {
        /* IMSA enum: 0 not registered, 1 registering, 2 registered,
         * 3 limited registration. These are not RIL's boolean values. */
        if (n != 4 || p[1] || p[2] || p[3] || p[0] > JI_REG_LIMITED_REGISTERED) goto done;
        status.registration = p[0];
    } else {
        p = jq_tlv(&r, 0x10, &n);
        if (!p || n != 1 || p[0] > 1) goto done;
        status.registration = p[0] ? JI_REG_REGISTERED : JI_REG_NOT_REGISTERED;
    }
    /* Stock SDM660 IMSA IDL: optional SIP response code TLV0x11 and
     * registration network TLV0x14. Deliberately ignore error-string TLV0x13
     * and associated-URI TLV0x15; they can contain private network data. */
    p = jq_tlv(&r, 0x11, &n);
    if (p) {
        if (n != 2) goto done;
        status.has_registration_error = 1;
        status.registration_error_code = jq_u16(p);
    }
    p = jq_tlv(&r, 0x14, &n);
    if (p) {
        if (n != 4 || p[0] > 2 || p[1] || p[2] || p[3]) goto done;
        status.has_registration_network = 1;
        status.registration_network = p[0];
    }
    if (exchange(0x21, NULL, 0, &r) ||
        optional_service(&r, 0x10, &status.has_sms, &status.sms) ||
        optional_service(&r, 0x11, &status.has_voice, &status.voice)) goto done;
    *out = status; rc = 0;
done:
    if (rc) { ims_ready = 0; jq_link_close(&ims_link); }
    pthread_mutex_unlock(&ims_lock); return rc;
}
int ji_read_pdp(struct ji_pdp_status *out)
{
    struct jq_reply r;
    struct ji_pdp_status status = {0};
    const unsigned char *p; size_t n;
    int rc = -1;
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&ims_lock);
    if (ready() || exchange(0x28, NULL, 0, &r)) goto done;
    p = jq_tlv(&r, 0x10, &n);
    if (p) {
        if (n != 1 || p[0] > 1) goto done;
        status.has_connected = 1; status.connected = p[0];
    }
    p = jq_tlv(&r, 0x11, &n);
    if (p) {
        if (n != 4 || p[1] || p[2] || p[3] || p[0] > 6) goto done;
        status.has_error = 1; status.error = p[0];
    }
    *out = status; rc = 0;
done:
    if (rc) { ims_ready = 0; jq_link_close(&ims_link); }
    pthread_mutex_unlock(&ims_lock); return rc;
}

int ji_poll(void)
{
    static struct ji_status previous;
    static int had_status = -1;
    struct ji_status status;
    struct ji_pdp_status pdp;
    int valid = !ji_read(&status);
    int changed = valid != had_status ||
                  (valid && memcmp(&previous, &status, sizeof(status)));
    if (changed) {
        if (valid) {
            IMS_LOG("registration=%u error_known=%u error=%u network_known=%u network=%u "
                    "sms_known=%u sms=%u voice_known=%u voice=%u (diagnostic only)",
                    status.registration, status.has_registration_error,
                    status.registration_error_code, status.has_registration_network,
                    status.registration_network, status.has_sms, status.sms,
                    status.has_voice, status.voice);
            previous = status;
        } else IMS_LOG("status unavailable; not assuming registered or unregistered");
        had_status = valid;
    }
    if (!ji_read_pdp(&pdp))
        IMS_LOG("IMSA PDP connected_known=%u connected=%u error_known=%u error=%u",
                pdp.has_connected, pdp.connected, pdp.has_error, pdp.error);
    else
        IMS_LOG("IMSA PDP status unavailable; no PDP state inferred");
    return changed;
}
