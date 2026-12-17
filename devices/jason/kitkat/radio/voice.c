/* Keep call queries/control on one primary-bound VOICE client. No automatic
 * dial/answer/hangup, network preferences, forwarding or NV configuration. */
#include "voice.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <telephony/ril.h>
#ifdef ANDROID
#include <android/log.h>
#define VOICE_LOG(...) __android_log_print(ANDROID_LOG_INFO, "jason-voice", __VA_ARGS__)
#else
#define VOICE_LOG(...) do { if (0) fprintf(stderr, __VA_ARGS__); } while (0)
#endif

static pthread_mutex_t voice_lock = PTHREAD_MUTEX_INITIALIZER;
static struct jq_link voice_link = {.fd = -1};
static int voice_ready;

static unsigned char call_ended[256];
static unsigned last_ended_id;
static int last_end_reason = -1;

static int end_reason(const struct jq_reply *reply, unsigned tag, unsigned id)
{
    size_t n;
    const unsigned char *p = jq_tlv(reply, tag, &n);
    int reason = -1;
    /* Count byte followed by (call ID, little-endian enum16) entries. */
    if (!p || !n || n != 1u + 3u * p[0]) return -1;
    for (unsigned i = 0; i < p[0]; ++i) {
        const unsigned char *entry = p + 1 + i * 3;
        if (entry[0] == id) {
            if (reason >= 0) return -1;
            reason = jq_u16(entry + 1);
        }
    }
    return reason;
}

/* Both paths run under voice_lock. A later snapshot can add a cause missing
 * from the event. */
static void voice_calls(const struct jq_reply *reply, int indication)
{
    size_t n;
    const unsigned char *p = jq_tlv(reply, indication ? 1 : 0x10, &n);
    if (!p || !n || p[0] > 32 || n != 1u + 7u * p[0]) return;
    if (indication) VOICE_LOG("actual call event count=%u", p[0]);
    for (unsigned i = 0; i < p[0]; ++i) {
        const unsigned char *v = p + 1 + i * 7;
        unsigned id = v[0];
        if (!id) continue;
        if (indication)
            VOICE_LOG("call id=%u state=%u type=%u direction=%u mode=%u",
                      id, v[1], v[2], v[3], v[4]);
        if (v[1] != 9) {
            call_ended[id] = 0;
            continue;
        }
        if (call_ended[id] && (id != last_ended_id || last_end_reason >= 0)) continue;

        int reason = end_reason(reply, indication ? 0x14 : 0x18, id);
        if (reason < 0 && indication) reason = end_reason(reply, 0x2a, id);
        if (!call_ended[id] || reason >= 0) {
            call_ended[id] = 1;
            last_ended_id = id;
            last_end_reason = reason;
            VOICE_LOG("call ended id=%u type=%u mode=%u qmi_reason=%d",
                      id, v[2], v[4], reason);
        }
    }
    /* Remote numbers/names and arbitrary TLV payloads are never logged. */
}

static void voice_indication(const struct jq_reply *reply, void *unused)
{
    (void)unused;
    if (reply->size >= 7 && jq_u16(reply->bytes + 3) == 0x2e) voice_calls(reply, 1);
}

int jv_last_call_failure(void)
{
    int reason;
    pthread_mutex_lock(&voice_lock);
    reason = last_end_reason;
    pthread_mutex_unlock(&voice_lock);
    /* QMI VOICE enums differ from the 3GPP causes expected by KitKat. */
    switch (reason) {
        case 25:  /* RELEASE_NORMAL */
        case 29:  /* CLIENT_END */
        case 145: /* NORMAL_CALL_CLEARING */ return CALL_FAIL_NORMAL;
        case 141: /* UNASSIGNED_NUMBER */ return CALL_FAIL_UNOBTAINABLE_NUMBER;
        case 146: /* USER_BUSY */ return CALL_FAIL_BUSY;
        case 157: /* NO_CIRCUIT_OR_CHANNEL_AVAILABLE */ return CALL_FAIL_CONGESTION;
        case 170: /* ACM_LIMIT_EXCEEDED */ return CALL_FAIL_ACM_LIMIT_EXCEEDED;
        case 115: /* CALL_BARRED */ return CALL_FAIL_CALL_BARRED;
        case 199: /* IMSI_UNKNOWN_IN_VLR */ return CALL_FAIL_IMSI_UNKNOWN_IN_VLR;
        case 200: /* IMEI_NOT_ACCEPTED */ return CALL_FAIL_IMEI_NOT_ACCEPTED;
        default: return CALL_FAIL_ERROR_UNSPECIFIED;
    }
}

void jv_clear_call_failure(void)
{
    pthread_mutex_lock(&voice_lock);
    memset(call_ended, 0, sizeof(call_ended));
    last_ended_id = 0;
    last_end_reason = -1;
    pthread_mutex_unlock(&voice_lock);
}

static int voice_exchange(unsigned message, const unsigned char *data, size_t size,
                          struct jq_reply *reply)
{
    const unsigned char *p; size_t n;
    if (jq_link_exchange(&voice_link, message, data, size, reply, voice_indication, NULL)) {
        VOICE_LOG("operation=0x%04x transport failure; no command retry", message);
        voice_ready = 0; jq_link_close(&voice_link); return -1;
    }
    p = jq_tlv(reply, 2, &n);
    if (p && n == 4 && !jq_u16(p) && !jq_u16(p + 2)) return 0;
    VOICE_LOG("operation=0x%04x result=%u error=%u", message,
              p && n == 4 ? jq_u16(p) : 65535,
              p && n == 4 ? jq_u16(p + 2) : 65535);
    return -1;
}
static int voice_connect(void)
{
    struct jq_reply reply;
    const unsigned char primary[] = {1,1,0,0};
    const unsigned char events[] = {0x13,1,0,1};
    if (voice_ready) return 0;
    if (voice_link.fd < 0 && jq_link_open(9, &voice_link)) return -1;
    /* Logical primary0 follows UIM provisioning, not physical slot numbering.
     * Qualcomm VOICE v2: Bind Subscription0x44; Call Events0x03/TLV0x13. */
    if (voice_exchange(0x44, primary, sizeof(primary), &reply) ||
        voice_exchange(3, events, sizeof(events), &reply)) {
        voice_ready = 0; jq_link_close(&voice_link); return -1;
    }
    voice_ready = 1;
    VOICE_LOG("primary subscription and call event client ready");
    return 0;
}
int jv_query(unsigned message, const unsigned char *data, size_t size, struct jq_reply *reply)
{
    int rc = -1;
    if (!reply || (size && !data) ||
        (message != 0x20 && message != 0x21 && message != 0x22 && message != 0x2f)) return -1;
    reply->size = 0;
    pthread_mutex_lock(&voice_lock);
    if (!voice_connect()) {
        if (jq_link_poll(&voice_link, voice_indication, NULL)) {
            voice_ready = 0; jq_link_close(&voice_link);
        } else {
            rc = voice_exchange(message, data, size, reply);
            if (!rc && message == 0x2f) voice_calls(reply, 0);
        }
    }
    pthread_mutex_unlock(&voice_lock);
    return rc;
}
