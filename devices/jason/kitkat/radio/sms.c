/* Experimental single-subscription 3GPP SMS. Stored modem copies are retained.
 * Recover unread stored messages; mark read only after Android's positive ACK.
 * No automatic test sends, route changes, message deletion, provisioning/NV
 * configuration edits or retries of uncertain sends. */
#include "qmi.h"
#include "sms.h"
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#ifdef ANDROID
#include <android/log.h>
#define SMS_LOG(...) __android_log_print(ANDROID_LOG_INFO, "jason-sms", __VA_ARGS__)
#else
#define SMS_LOG(...) do { if (0) fprintf(stderr, __VA_ARGS__); } while (0)
#endif

#define SMS_BYTES 512
#define SMS_QUEUE 8
#define WMS_SMSC_BYTES 11
struct sms_event {
    unsigned transaction, storage, index;
    unsigned char bytes[SMS_BYTES];
    size_t size;
    int stored, needs_ack, ims;
};
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct jq_link sms_link = {.fd = -1};
static const struct RIL_Env *env;
static struct sms_event queue[SMS_QUEUE], pending;
static unsigned head, count;
static int started, subscribed, awaiting_ack, pending_mark;
static unsigned scan_tick;
static int queued(unsigned storage, unsigned index);

static int unhex(const char *text, unsigned char *bytes, size_t cap)
{
    size_t n;
    if (!text || (n = strlen(text)) % 2 || n / 2 > cap) return -1;
    for (size_t i = 0; i < n / 2; ++i) {
        unsigned v = 0;
        for (unsigned j = 0; j < 2; ++j) {
            unsigned char c = text[2*i+j]; unsigned d;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else return -1;
            v = (v << 4) | d;
        }
        bytes[i] = v;
    }
    return (int)(n / 2);
}
static void hex(const unsigned char *bytes, size_t n, char *text)
{
    static const char digits[] = "0123456789ABCDEF";
    for (size_t i = 0; i < n; ++i) { text[2*i] = digits[bytes[i] >> 4]; text[2*i+1] = digits[bytes[i] & 15]; }
    text[2*n] = 0;
}
static uint32_t u32(const unsigned char *p)
{ return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static int success(const struct jq_reply *r)
{
    size_t n; const unsigned char *p = jq_tlv(r, 2, &n);
    return p && n == 4 && !jq_u16(p) && !jq_u16(p + 2);
}
static void indication(const struct jq_reply *r, void *opaque)
{
    struct sms_event event;
    const unsigned char *p; size_t n;
    (void)opaque;
    if (jq_u16(r->bytes + 3) != 1 || count == SMS_QUEUE) return;
    memset(&event, 0, sizeof(event));
    p = jq_tlv(r, 0x11, &n);
    if (p) {
        const unsigned char *smsc;
        size_t smsc_size, tpdu_size;
        if (n < 8 || p[0] > 1 || p[5] != 6) return;
        tpdu_size = jq_u16(p + 6);
        if (!tpdu_size || n != 8 + tpdu_size) return;
        /* A separate SMSC TLV carries its length octet followed by the
         * address. KitKat needs that prefix before the transfer TPDU. */
        smsc = jq_tlv(r, 0x15, &smsc_size);
        if (smsc && (!smsc_size || smsc_size > 1 + WMS_SMSC_BYTES ||
                     smsc[0] != smsc_size - 1)) return;
        if (tpdu_size > sizeof(event.bytes) - smsc_size) return;
        if (smsc) memcpy(event.bytes, smsc, smsc_size);
        memcpy(event.bytes + smsc_size, p + 8, tpdu_size);
        event.needs_ack = !p[0]; event.transaction = u32(p + 1);
        event.size = smsc_size + tpdu_size;
    } else {
        p = jq_tlv(r, 0x10, &n);
        if (!p || n != 5 || p[0] > 1) return;
        event.stored = 1; event.storage = p[0]; event.index = u32(p + 1);
    }
    p = jq_tlv(r, 0x16, &n);
    if (p) { if (n != 1 || p[0] > 1) return; event.ims = p[0]; }
    if (event.stored && queued(event.storage, event.index)) return;
    queue[(head + count++) % SMS_QUEUE] = event;
}
static int exchange(unsigned message, const unsigned char *p, size_t n, struct jq_reply *r)
{
    size_t size; const unsigned char *result;
    int rc = jq_link_exchange(&sms_link, message, p, n, r, indication, NULL);
    if (rc) { SMS_LOG("WMS operation=0x%04x transport failed; no submission retry", message); return -1; }
    if (success(r)) return 0;
    result = jq_tlv(r, 2, &size);
    SMS_LOG("WMS operation=0x%04x result=%u error=%u", message,
            result && size == 4 ? jq_u16(result) : 65535,
            result && size == 4 ? jq_u16(result + 2) : 65535);
    return -1;
}
static int ready(void)
{
    struct jq_reply r;
    const unsigned char report[] = {0x10, 1, 0, 1};
    const unsigned char primary[] = {1, 1, 0, 1};
    const unsigned char binding[] = {1, 1, 0, 0};
    if (sms_link.fd < 0) {
        subscribed = 0;
        if (jq_link_open(5, &sms_link)) return -1;
    }
    if (!subscribed) {
        /* Bind the logical primary subscription, not a physical SIM-slot ID.
         * UIM's primary-GW provisioning already selects the actual card. */
        if (exchange(0x4c, binding, sizeof(binding), &r) ||
            exchange(0x45, primary, sizeof(primary), &r) ||
            exchange(1, report, sizeof(report), &r)) { jq_link_close(&sms_link); return -1; }
        subscribed = 1;
        scan_tick = 0;
        SMS_LOG("WMS primary client and event subscription ready (storage routes preserved)");
    }
    return 0;
}
static int queued(unsigned storage, unsigned index)
{
    if ((awaiting_ack || pending_mark) && pending.stored && pending.storage == storage && pending.index == index) return 1;
    for (unsigned i = 0; i < count; ++i) {
        const struct sms_event *e = &queue[(head + i) % SMS_QUEUE];
        if (e->stored && e->storage == storage && e->index == index) return 1;
    }
    return 0;
}
static void rescan(void)
{
    struct jq_reply r;
    for (unsigned storage = 0; storage <= 1 && count < SMS_QUEUE; ++storage) {
        /* Actual Qualcomm WMS v1 IDL: tag filter=0x10, mode=0x11.
         * Some libqmi schemas list these as 0x11/0x12; the latter returns
         * MissingArgument(17) on jason. Read unread MT indexes only. */
        unsigned char request[] = {1,1,0,storage,0x10,1,0,1,0x11,1,0,1};
        const unsigned char *p; size_t n; uint32_t entries;
        if (exchange(0x31, request, sizeof(request), &r)) continue;
        p = jq_tlv(&r, 1, &n);
        if (!p || n < 4 || (entries = u32(p)) > (n - 4) / 5 || n != 4u + 5u * entries) continue;
        for (uint32_t i = 0; i < entries && count < SMS_QUEUE; ++i) {
            struct sms_event event;
            unsigned index = u32(p + 4 + 5 * i);
            if (p[8 + 5 * i] != 1 || queued(storage, index)) continue;
            memset(&event, 0, sizeof(event)); event.stored = 1;
            event.storage = storage; event.index = index;
            queue[(head + count++) % SMS_QUEUE] = event;
        }
    }
}
static void dispatch(void)
{
    struct jq_reply r;
    char text[SMS_BYTES * 2 + 1];
    struct sms_event event;
    const unsigned char *p; size_t n;
    unsigned mti;
    unsigned char request[12] = {1,5,0};
    if (awaiting_ack || pending_mark || !count || !env) return;
    event = queue[head]; head = (head + 1) % SMS_QUEUE; --count;
    if (event.stored) {
        request[3] = event.storage;
        for (unsigned i = 0; i < 4; ++i) request[4+i] = event.index >> (8*i);
        request[8] = 0x10; request[9] = 1; request[10] = 0; request[11] = 1;
        if (exchange(0x22, request, sizeof(request), &r)) return;
        p = jq_tlv(&r, 1, &n);
        if (!p || n < 4 || (p[0] != 0 && p[0] != 1) || p[1] != 6 ||
            n != 4u + jq_u16(p + 2) || jq_u16(p + 2) > SMS_BYTES) return;
        event.size = jq_u16(p + 2); memcpy(event.bytes, p + 4, event.size);
    }
    if (event.size < 2 || event.bytes[0] >= event.size - 1) return;
    mti = event.bytes[1 + event.bytes[0]] & 3;
    if (mti != 0 && mti != 2) return;
    pending = event; awaiting_ack = 1;
    SMS_LOG("dispatching 3GPP message to Android (stored=%d)", event.stored);
    hex(event.bytes, event.size, text);
    env->OnUnsolicitedResponse(mti == 2 ? RIL_UNSOL_RESPONSE_NEW_SMS_STATUS_REPORT :
                               RIL_UNSOL_RESPONSE_NEW_SMS, text, strlen(text));
}
static void mark_read(void)
{
    struct jq_reply r;
    unsigned char mark[] = {1,6,0,pending.storage,0,0,0,0,0,0x10,1,0,1};
    for (unsigned i = 0; i < 4; ++i) mark[4+i] = pending.index >> (8*i);
    /* Retry only this idempotent metadata update if it fails, never delivery
     * or submission: Android has already durably accepted the message. */
    if (!exchange(0x23, mark, sizeof(mark), &r)) {
        pending_mark = 0; memset(&pending, 0, sizeof(pending));
    }
}
static void *worker(void *unused)
{
    (void)unused;
    for (;;) {
        pthread_mutex_lock(&lock);
        if (!ready()) {
            if (jq_link_poll(&sms_link, indication, NULL)) { jq_link_close(&sms_link); subscribed = 0; }
            else {
                if (pending_mark) mark_read();
                if (!(scan_tick++ % 20)) rescan();
                dispatch();
            }
        }
        pthread_mutex_unlock(&lock);
        usleep(250000);
    }
    return NULL;
}
void jr_sms_start(const struct RIL_Env *environment)
{
    pthread_t thread;
    pthread_mutex_lock(&lock);
    if (!started) {
        env = environment;
        if (!pthread_create(&thread, NULL, worker, NULL)) { pthread_detach(thread); started = 1; }
    }
    pthread_mutex_unlock(&lock);
}
int jr_sms_send(const void *data, size_t length, RIL_SMS_Response *out)
{
    const char *const *args = data;
    unsigned char raw[SMS_BYTES], request[SMS_BYTES + 6];
    struct jq_reply r;
    const unsigned char *p; size_t n;
    int smsc, tpdu, rc = -1;
    if (!data || length != 2 * sizeof(char *) || !args[1] || !out) return -1;
    memset(out, 0, sizeof(*out));
    smsc = args[0] ? unhex(args[0], raw, sizeof(raw)) : 1;
    if (!args[0]) raw[0] = 0;
    if (smsc < 1 || raw[0] != smsc - 1) return -1;
    tpdu = unhex(args[1], raw + smsc, sizeof(raw) - smsc);
    if (tpdu < 2 || (raw[smsc] & 3) != 1) return -1;
    n = (size_t)(smsc + tpdu);
    request[0] = 1; request[1] = (n + 3) & 255; request[2] = (n + 3) >> 8;
    request[3] = 6; request[4] = n & 255; request[5] = n >> 8;
    memcpy(request + 6, raw, n);
    pthread_mutex_lock(&lock);
    if (!ready() && !exchange(0x20, request, n + 6, &r)) {
        p = jq_tlv(&r, 1, &n);
        if (p && n == 2) { out->messageRef = jq_u16(p); rc = 0; }
    }
    /* Do not retry an uncertain submission: the network may have accepted it. */
    pthread_mutex_unlock(&lock); return rc;
}
int jr_sms_memory(const void *data, size_t length)
{
    struct jq_reply r; int rc;
    const int *available = data;
    unsigned char request[] = {1,1,0,0};
    if (!available || length != sizeof(int) || (*available != 0 && *available != 1)) return -1;
    request[3] = *available;
    pthread_mutex_lock(&lock);
    /* WMS SET_MEMORY_STATUS is 0x003b; 0x003f is MEMORY_FULL_IND. */
    rc = ready() ? -1 : exchange(0x3b, request, sizeof(request), &r);
    pthread_mutex_unlock(&lock); return rc;
}
int jr_sms_ack(const void *data, size_t length)
{
    const int *args = data;
    struct jq_reply r;
    unsigned char request[18] = {1, 6, 0}; size_t n = 9;
    int rc = -1;
    if (!args || length != 2 * sizeof(int) || (args[0] != 0 && args[0] != 1) ||
        args[1] < 0 || args[1] > 255) return -1;
    pthread_mutex_lock(&lock);
    if (awaiting_ack) {
        if (!pending.needs_ack) rc = 0; /* Stored/auto-acked by modem, not a new network ACK. */
        else if (sms_link.fd >= 0) {
            for (unsigned i = 0; i < 4; ++i) request[3+i] = pending.transaction >> (8*i);
            request[7] = 1; request[8] = args[0];
            if (!args[0]) {
                request[9] = 0x11; request[10] = 2; request[11] = 0;
                request[12] = args[1] == 0xd3 ? 22 : 111; request[13] = args[1]; n = 14;
            }
            if (pending.ims) { request[n++] = 0x12; request[n++] = 1; request[n++] = 0; request[n++] = 1; }
            rc = exchange(0x37, request, n, &r);
        }
        if (!rc) {
            awaiting_ack = 0;
            if (pending.stored && args[0]) {
                /* Only the read tag changes; the stored PDU is never deleted. */
                pending_mark = 1; mark_read();
            }
            SMS_LOG("Android SMS acknowledgement accepted (success=%d)", args[0]);
            if (!pending_mark) memset(&pending, 0, sizeof(pending));
        }
    }
    pthread_mutex_unlock(&lock); return rc;
}
