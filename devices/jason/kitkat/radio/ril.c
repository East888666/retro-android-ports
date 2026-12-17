/* Experimental KitKat single-subscription registration bridge.
 * Every SIM, registration and signal value is read from the modem.
 * Read-only UIM files and GSM SMS are experimental.
 * Basic call control and single-bearer PDP are experimental; call audio and SIM write/PIN
 * commands remain unsupported. No call or SMS is originated automatically.
 */
#include "qmi.h"
#include "sim.h"
#include "sms.h"
#include "voice.h"
#include "ims.h"
#include "data.h"
#include "nas.h"
#include <telephony/ril.h>
#include <limits.h>
#include <stdint.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#ifdef ANDROID
#include <android/log.h>
#endif

static const struct RIL_Env *environment;
static RIL_RadioState radio_state = RADIO_STATE_UNAVAILABLE;

static RIL_RadioState current_state(void)
{
    return radio_state;
}

static int network(struct jq_network *net)
{
    struct jq_reply reply;
    return jq_query(3, 0x24, NULL, 0, &reply) || jq_network_parse(&reply, net);
}

static int signal_strength(RIL_SignalStrength_v8 *out)
{
    struct jq_reply reply;
    const unsigned char *p;
    size_t n;
    int rssi, rsrq, rsrp, snr;
    memset(out, 0, sizeof(*out));
    out->GW_SignalStrength.signalStrength = 99;
    out->GW_SignalStrength.bitErrorRate = 99;
    out->CDMA_SignalStrength.dbm = -1; out->CDMA_SignalStrength.ecio = -1;
    out->EVDO_SignalStrength.dbm = -1; out->EVDO_SignalStrength.ecio = -1;
    out->EVDO_SignalStrength.signalNoiseRatio = -1;
    out->LTE_SignalStrength.signalStrength = 99;
    out->LTE_SignalStrength.rsrp = INT_MAX; out->LTE_SignalStrength.rsrq = INT_MAX;
    out->LTE_SignalStrength.rssnr = INT_MAX; out->LTE_SignalStrength.cqi = INT_MAX;
    out->LTE_SignalStrength.timingAdvance = INT_MAX;
    if (jq_query(3, 0x4f, NULL, 0, &reply)) return -1;
    p = jq_tlv(&reply, 0x14, &n);
    if (!p || n != 6) return -1;
    rssi = (int8_t)p[0]; rsrq = (int8_t)p[1];
    rsrp = (int16_t)jq_u16(p + 2); snr = (int16_t)jq_u16(p + 4);
    if (rssi >= -113 && rssi <= -51) out->LTE_SignalStrength.signalStrength = (rssi + 113) / 2;
    if (rsrp >= -140 && rsrp <= -44) out->LTE_SignalStrength.rsrp = -rsrp;
    if (rsrq >= -20 && rsrq <= -3) out->LTE_SignalStrength.rsrq = -rsrq;
    if (snr >= -200 && snr <= 300) out->LTE_SignalStrength.rssnr = snr;
    return 0;
}

static int card_status(RIL_CardStatus_v6 *out, char *aid)
{
    struct jq_reply reply;
    struct jq_sim sim;
    RIL_AppStatus *app;
    static const char hex[] = "0123456789ABCDEF";
    memset(out, 0, sizeof(*out));
    out->gsm_umts_subscription_app_index = -1;
    out->cdma_subscription_app_index = -1; out->ims_subscription_app_index = -1;
    if (jq_query(11, 0x2f, NULL, 0, &reply) || jq_sim_parse(&reply, &sim)) return -1;
    if (!sim.slot) { out->card_state = RIL_CARDSTATE_ABSENT; return 0; }
    out->card_state = RIL_CARDSTATE_PRESENT;
    out->universal_pin_state = sim.upin <= 5 ? (RIL_PinState)sim.upin : RIL_PINSTATE_UNKNOWN;
    if (!sim.app_type) return 0;
    out->num_applications = 1; out->gsm_umts_subscription_app_index = 0;
    app = &out->applications[0];
    app->app_type = (RIL_AppType)sim.app_type;
    switch (sim.app_state) {
        case 1: app->app_state = RIL_APPSTATE_DETECTED; break;
        case 2: app->app_state = RIL_APPSTATE_PIN; break;
        case 3: app->app_state = RIL_APPSTATE_PUK; break;
        case 4: app->app_state = RIL_APPSTATE_SUBSCRIPTION_PERSO; break;
        case 7: app->app_state = RIL_APPSTATE_READY; break;
        default: app->app_state = RIL_APPSTATE_UNKNOWN; break;
    }
    app->pin1_replaced = sim.pin1_replaced;
    app->pin1 = sim.pin1 <= 5 ? (RIL_PinState)sim.pin1 : RIL_PINSTATE_UNKNOWN;
    app->pin2 = sim.pin2 <= 5 ? (RIL_PinState)sim.pin2 : RIL_PINSTATE_UNKNOWN;
    for (unsigned i = 0; i < sim.aid_size; ++i) {
        aid[2 * i] = hex[sim.aid[i] >> 4]; aid[2 * i + 1] = hex[sim.aid[i] & 15];
    }
    aid[sim.aid_size * 2] = 0; app->aid_ptr = aid;
    return 0;
}

#define JASON_MAX_CALLS 32
static pthread_mutex_t dialed_number_lock = PTHREAD_MUTEX_INITIALIZER;
static char dialed_numbers[256][82];
static unsigned char dialed_number_valid[256];
static void clear_voice_state(void)
{
    pthread_mutex_lock(&dialed_number_lock);
    memset(dialed_numbers, 0, sizeof(dialed_numbers));
    memset(dialed_number_valid, 0, sizeof(dialed_number_valid));
    jv_clear_call_failure();
    pthread_mutex_unlock(&dialed_number_lock);
}
/* Caller-owned number storage stays alive through OnRequestComplete. */
static int read_current_calls(RIL_Call *calls, RIL_Call **list,
                         char numbers[JASON_MAX_CALLS * 2][82], size_t *count)
{
    struct jq_reply reply;
    const unsigned char *p;
    unsigned char seen[256] = {0}, remote_ids[JASON_MAX_CALLS] = {0};
    unsigned char presentations[JASON_MAX_CALLS] = {0};
    size_t n, remote_count = 0;
    *count = 0;
    unsigned char live[256] = {0};
    memset(numbers, 0, JASON_MAX_CALLS * 2 * 82);
    if (jv_query(0x2f, NULL, 0, &reply)) return -1;
    p = jq_tlv(&reply, 0x10, &n);
    /* A successful result without its call array is not evidence of idle. */
    if (!p || !n || p[0] > JASON_MAX_CALLS || n != 1u + 7u * p[0]) return -1;
    {
        const unsigned char *remote = jq_tlv(&reply, 0x11, &n);
        if (remote) {
            size_t pos = 1;
            if (!n || remote[0] > JASON_MAX_CALLS) return -1;
            for (unsigned i = 0; i < remote[0]; ++i) {
                unsigned id, pi, length;
                if (n - pos < 3) return -1;
                id = remote[pos++]; pi = remote[pos++]; length = remote[pos++];
                if (!id || remote_count >= JASON_MAX_CALLS || (pi != 0 && pi != 1 && pi != 2 && pi != 4) || length > 81 ||
                    length > n - pos) return -1;
                if (pi == 0 || pi == 4) {
                    if (length == 1 && remote[pos] == '+') return -1;
                    for (unsigned j = 0; j < length; ++j) {
                        unsigned char c = remote[pos + j];
                        if ((c < '0' || c > '9') && c != '*' && c != '#' &&
                            !(j == 0 && c == '+')) return -1;
                    }
                }
                for (size_t j = 0; j < remote_count; ++j)
                    if (remote_ids[j] == id) return -1;
                remote_ids[remote_count] = id;
                presentations[remote_count] = pi;
                if ((pi == 0 || pi == 4) && length) {
                    memcpy(numbers[remote_count], remote + pos, length);
                    numbers[remote_count][length] = '\0';
                }
                ++remote_count;
                pos += length;
            }
            if (pos != n) return -1;
        }
    }
    for (unsigned i = 0; i < p[0]; ++i) {
        const unsigned char *v = p + 1 + 7 * i;
        RIL_Call *call;
        RIL_CallState state;
        if (!v[0] || seen[v[0]]++ || v[5] > 1 || v[6] > 1 ||
            (v[2] != 0 && v[2] != 2 && v[2] != 9) ||
            (v[3] != 1 && v[3] != 2)) return -1;
        switch (v[1]) {
            case 1: case 4: state = RIL_CALL_DIALING; break;
            case 2: case 10: case 11: state = RIL_CALL_INCOMING; break;
            case 3: state = RIL_CALL_ACTIVE; break;
            case 5: state = RIL_CALL_ALERTING; break;
            case 6: state = RIL_CALL_HOLDING; break;
            case 7: state = RIL_CALL_WAITING; break;
            case 9: continue; /* Explicitly ended, not an active call. */
            default: return -1;
        }
        call = &calls[*count]; memset(call, 0, sizeof(*call));
        call->state = state; call->index = v[0]; call->toa = 129;
        call->isMpty = v[5]; call->isMT = v[3] == 2; call->als = v[6];
        call->isVoice = 1;
        live[call->index] = 1;
        call->numberPresentation = 2; call->namePresentation = 2;
        int has_remote_identity = 0;
        for (size_t j = 0; j < remote_count; ++j) {
            if (remote_ids[j] == call->index) {
                has_remote_identity = 1;
                unsigned pi = presentations[j];
                call->numberPresentation = pi == 1 ? 1 : pi == 4 ? 3 : pi == 2 ? 2 : 0;
                if ((pi == 0 || pi == 4) && numbers[j][0]) {
                    call->number = numbers[j];
                    call->toa = call->number[0] == '+' ? 145 : 129;
                }
                break;
            }
        }
        /* Originate Call already gives us the destination and call ID. Keep
         * that identity while the modem's remote-party TLV is still absent;
         * never override an explicit restricted/unavailable indication. */
        if (!has_remote_identity && !call->isMT) {
            if (dialed_number_valid[call->index]) {
                memcpy(numbers[JASON_MAX_CALLS + *count],
                       dialed_numbers[call->index], sizeof(dialed_numbers[0]));
                call->number = numbers[JASON_MAX_CALLS + *count];
                call->numberPresentation = 0;
                call->toa = call->number[0] == '+' ? 145 : 129;
            }
        }
        list[(*count)++] = call;
    }
    for (size_t j = 0; j < remote_count; ++j)
        if (!seen[remote_ids[j]]) return -1;
    /* KitKat requires its sparse call list in ascending modem-ID order. */
    for (size_t i = 1; i < *count; ++i) {
        RIL_Call *call = list[i]; size_t j = i;
        while (j && list[j - 1]->index > call->index) { list[j] = list[j - 1]; --j; }
        list[j] = call;
    }
    for (unsigned id = 1; id < 256; ++id) {
        if (!live[id]) {
            dialed_number_valid[id] = 0;
            dialed_numbers[id][0] = '\0';
        }
    }
    for (size_t i = 0; i < *count; ++i)
        if (list[i]->isMT || list[i]->numberPresentation == 1 ||
            list[i]->numberPresentation == 2) {
            dialed_number_valid[list[i]->index] = 0;
            dialed_numbers[list[i]->index][0] = '\0';
        }
    return 0;
}

static int current_calls(RIL_Call *calls, RIL_Call **list,
                         char numbers[JASON_MAX_CALLS * 2][82], size_t *count)
{
    int rc;
    /* Serialize the snapshot and its cache cleanup with DIAL completion.
     * An older poll must not erase a new destination after DIAL returns. */
    pthread_mutex_lock(&dialed_number_lock);
    rc = read_current_calls(calls, list, numbers, count);
    pthread_mutex_unlock(&dialed_number_lock);
    return rc;
}

static int call_id_command(unsigned message, unsigned id)
{
    struct jq_reply reply;
    unsigned char request[] = {1,1,0,id};
    const unsigned char *p; size_t n;
    if (!id || id > 255 || jv_query(message, request, sizeof(request), &reply)) return -1;
    p = jq_tlv(&reply, 0x10, &n);
    return p && n == 1 && p[0] == id ? 0 : -1;
}

static int incoming_id(int include_held)
{
    RIL_Call calls[JASON_MAX_CALLS], *list[JASON_MAX_CALLS]; size_t count;
    char numbers[JASON_MAX_CALLS * 2][82];
    int id = 0;
    if (current_calls(calls, list, numbers, &count)) return -1;
    for (size_t i = 0; i < count; ++i) {
        if (list[i]->state != RIL_CALL_INCOMING && list[i]->state != RIL_CALL_WAITING &&
            !(include_held && list[i]->state == RIL_CALL_HOLDING)) continue;
        if (id) return -1; /* Never answer/reject an ambiguous subscription. */
        id = list[i]->index;
    }
    return id ? id : -1;
}

static int dial_call(const void *data, size_t length, unsigned *call_id)
{
    const RIL_Dial *dial = data;
    struct jq_reply reply;
    unsigned char request[84];
    const unsigned char *p; size_t n;
    if (call_id) *call_id = 0;
    if (!dial || !call_id || length != sizeof(*dial) || !dial->address || dial->clir || dial->uusInfo) return -1;
    n = strnlen(dial->address, 82);
    if (!n || n > 81 || (n == 1 && dial->address[0] == '+')) return -1;
    for (size_t i = 0; i < n; ++i) {
        char c = dial->address[i];
        if ((c < '0' || c > '9') && c != '*' && c != '#' && !(i == 0 && c == '+')) return -1;
    }
    request[0] = 1; request[1] = n; request[2] = 0;
    memcpy(request + 3, dial->address, n);
    /* This is reached only through a real framework/user DIAL request.
     * An uncertain response is an error, never a reason to redial. */
    if (jv_query(0x20, request, n + 3, &reply)) return -1;
    p = jq_tlv(&reply, 0x10, &n);
    if (!p || n != 1 || !p[0]) return -1;
    *call_id = p[0];
    return 0;
}

static void completed(RIL_Token token, RIL_Errno error, void *data, size_t size)
{ environment->OnRequestComplete(token, error, data, size); }

static const struct {
    int ril;
    enum jn_network_mode nas;
} preferred_networks[] = {
    { PREF_NET_TYPE_GSM_WCDMA, JN_NETWORK_WCDMA_PREFERRED },
    { PREF_NET_TYPE_GSM_ONLY, JN_NETWORK_GSM_ONLY },
    { PREF_NET_TYPE_LTE_GSM_WCDMA, JN_NETWORK_LTE_GSM_WCDMA }
};

static void preferred_network(int request, const void *data, size_t length, RIL_Token token)
{
    enum jn_network_mode nas;
    size_t count = sizeof(preferred_networks) / sizeof(preferred_networks[0]);
    if (request == RIL_REQUEST_GET_PREFERRED_NETWORK_TYPE) {
        if (!data && !length && !jn_read_network_mode(&nas)) {
            for (size_t i = 0; i < count; ++i) {
                if (preferred_networks[i].nas == nas) {
                    int mode = preferred_networks[i].ril;
                    completed(token, RIL_E_SUCCESS, &mode, sizeof(mode));
                    return;
                }
            }
        }
    } else if (data && length == sizeof(int)) {
        for (size_t i = 0; i < count; ++i) {
            if (preferred_networks[i].ril == *(const int *)data) {
                int failed = jn_set_network_mode(preferred_networks[i].nas);
                completed(token, failed ? RIL_E_GENERIC_FAILURE : RIL_E_SUCCESS, NULL, 0);
                return;
            }
        }
        completed(token, RIL_E_REQUEST_NOT_SUPPORTED, NULL, 0);
        return;
    }
    completed(token, RIL_E_GENERIC_FAILURE, NULL, 0);
}

static int supports(int request)
{
    switch (request) {
        case RIL_REQUEST_GET_SIM_STATUS: case RIL_REQUEST_RADIO_POWER:
        case RIL_REQUEST_SIGNAL_STRENGTH: case RIL_REQUEST_VOICE_REGISTRATION_STATE:
        case RIL_REQUEST_DATA_REGISTRATION_STATE: case RIL_REQUEST_OPERATOR:
        case RIL_REQUEST_BASEBAND_VERSION: case RIL_REQUEST_VOICE_RADIO_TECH:
        case RIL_REQUEST_GET_CURRENT_CALLS: case RIL_REQUEST_QUERY_NETWORK_SELECTION_MODE:
        case RIL_REQUEST_GET_PREFERRED_NETWORK_TYPE: case RIL_REQUEST_SET_PREFERRED_NETWORK_TYPE:
        case RIL_REQUEST_GET_IMSI: case RIL_REQUEST_SIM_IO:
        case RIL_REQUEST_GET_IMEI: case RIL_REQUEST_GET_IMEISV:
        case RIL_REQUEST_SEND_SMS: case RIL_REQUEST_SEND_SMS_EXPECT_MORE:
        case RIL_REQUEST_SMS_ACKNOWLEDGE:
        case RIL_REQUEST_REPORT_SMS_MEMORY_STATUS:
        case RIL_REQUEST_IMS_REGISTRATION_STATE:
        case RIL_REQUEST_LAST_CALL_FAIL_CAUSE: case RIL_REQUEST_LAST_DATA_CALL_FAIL_CAUSE:
        case RIL_REQUEST_SETUP_DATA_CALL: case RIL_REQUEST_DATA_CALL_LIST:
        case RIL_REQUEST_DEACTIVATE_DATA_CALL:
        case RIL_REQUEST_DIAL: case RIL_REQUEST_HANGUP:
        case RIL_REQUEST_ANSWER: case RIL_REQUEST_UDUB:
        case RIL_REQUEST_HANGUP_WAITING_OR_BACKGROUND:
        case RIL_REQUEST_SCREEN_STATE: return 1;
        default: return 0;
    }
}

static void on_request(int request, void *data, size_t length, RIL_Token token)
{
    struct jq_network net;
    if (!supports(request)) { completed(token, RIL_E_REQUEST_NOT_SUPPORTED, NULL, 0); return; }
    if (request == RIL_REQUEST_GET_PREFERRED_NETWORK_TYPE ||
        request == RIL_REQUEST_SET_PREFERRED_NETWORK_TYPE) {
        preferred_network(request, data, length, token);
        return;
    }
    if (request == RIL_REQUEST_SETUP_DATA_CALL) {
        struct jd_call call;
        if (radio_state != RADIO_STATE_ON) {
            completed(token, RIL_E_RADIO_NOT_AVAILABLE, NULL, 0); return;
        }
        if (jd_setup(data, length, &call)) completed(token, RIL_E_GENERIC_FAILURE, NULL, 0);
        else {
            completed(token, RIL_E_SUCCESS, &call.ril, sizeof(call.ril));
            if (!call.ril.status)
                environment->OnUnsolicitedResponse(RIL_UNSOL_DATA_CALL_LIST_CHANGED, &call.ril, sizeof(call.ril));
        }
        return;
    }
    if (request == RIL_REQUEST_DATA_CALL_LIST) {
        struct jd_call call; size_t count;
        if (data || length || jd_list(&call, &count))
            completed(token, RIL_E_GENERIC_FAILURE, NULL, 0);
        else completed(token, RIL_E_SUCCESS, count ? &call.ril : NULL, count * sizeof(call.ril));
        return;
    }
    if (request == RIL_REQUEST_DEACTIVATE_DATA_CALL) {
        completed(token, jd_deactivate(data, length) ? RIL_E_GENERIC_FAILURE : RIL_E_SUCCESS, NULL, 0);
        return;
    }
    if (request == RIL_REQUEST_IMS_REGISTRATION_STATE) {
        struct ji_status ims;
        int state[2] = {0, RADIO_TECH_3GPP};
        if (data || length || ji_read(&ims)) {
            completed(token, RIL_E_GENERIC_FAILURE, NULL, 0); return;
        }
        /* KitKat uses this answer to choose IMS_SEND_SMS. A VoLTE-only
         * registration must not redirect the working WMS SMS path to an
         * unimplemented request. IMSA's REGISTERED enum is 2, not 1. */
        state[0] = ims.registration == JI_REG_REGISTERED &&
                   ims.has_sms && ims.sms == 2 &&
                   supports(RIL_REQUEST_IMS_SEND_SMS);
        /* The actual KitKat ImsSMSDispatcher.updateImsInfo reads [1] even
         * when [0] is zero. Always include the family to avoid an AIOOBE. */
        completed(token, RIL_E_SUCCESS, state, sizeof(state));
        return;
    }
    if (request == RIL_REQUEST_LAST_CALL_FAIL_CAUSE ||
        request == RIL_REQUEST_LAST_DATA_CALL_FAIL_CAUSE) {
        if (data || length) {
            completed(token, RIL_E_GENERIC_FAILURE, NULL, 0);
            return;
        }
        int cause = request == RIL_REQUEST_LAST_CALL_FAIL_CAUSE ?
                    jv_last_call_failure() : jd_last_failure();
        completed(token, RIL_E_SUCCESS, &cause, sizeof(cause));
        return;
    }
    if (request == RIL_REQUEST_DIAL) {
        unsigned id = 0;
        int rc;
        pthread_mutex_lock(&dialed_number_lock);
        rc = dial_call(data, length, &id);
        if (!rc) {
            const RIL_Dial *dial = data;
            size_t n = strlen(dial->address);
            memcpy(dialed_numbers[id], dial->address, n + 1);
            dialed_number_valid[id] = 1;
        }
        pthread_mutex_unlock(&dialed_number_lock);
        completed(token, rc ? RIL_E_GENERIC_FAILURE : RIL_E_SUCCESS, NULL, 0); return;
    }
    if (request == RIL_REQUEST_HANGUP) {
        int rc = -1;
        if (data && length == sizeof(int) && *(int *)data > 0 && *(int *)data <= 255)
            rc = call_id_command(0x21, *(int *)data);
        completed(token, rc ? RIL_E_GENERIC_FAILURE : RIL_E_SUCCESS, NULL, 0); return;
    }
    if (request == RIL_REQUEST_ANSWER || request == RIL_REQUEST_UDUB ||
        request == RIL_REQUEST_HANGUP_WAITING_OR_BACKGROUND) {
        int id = data || length ? -1 : incoming_id(request == RIL_REQUEST_HANGUP_WAITING_OR_BACKGROUND);
        int rc = id > 0 ? call_id_command(request == RIL_REQUEST_ANSWER ? 0x22 : 0x21, id) : -1;
        completed(token, rc ? RIL_E_GENERIC_FAILURE : RIL_E_SUCCESS, NULL, 0); return;
    }
    if (request == RIL_REQUEST_GET_IMSI) {
        const char *aid = NULL; char imsi[16];
        if (data || length) {
            if (!data || length != sizeof(char *)) goto unavailable;
            aid = ((const char *const *)data)[0];
        }
        if (jr_imsi(aid, imsi, sizeof(imsi))) goto unavailable;
        completed(token, RIL_E_SUCCESS, imsi, strlen(imsi) + 1); return;
    }
    if (request == RIL_REQUEST_SIM_IO) {
        RIL_SIM_IO_Response response; char text[8192]; int rc;
        if (!data || length != sizeof(RIL_SIM_IO_v6)) {
            completed(token, RIL_E_GENERIC_FAILURE, NULL, 0); return;
        }
        rc = jr_sim_io(data, &response, text, sizeof(text));
        if (rc) completed(token, rc == -2 ? RIL_E_REQUEST_NOT_SUPPORTED : RIL_E_GENERIC_FAILURE, NULL, 0);
        else completed(token, RIL_E_SUCCESS, &response, sizeof(response));
        return;
    }
    if (request == RIL_REQUEST_SEND_SMS || request == RIL_REQUEST_SEND_SMS_EXPECT_MORE) {
        RIL_SMS_Response response;
        if (jr_sms_send(data, length, &response)) completed(token, RIL_E_GENERIC_FAILURE, NULL, 0);
        else completed(token, RIL_E_SUCCESS, &response, sizeof(response));
        return;
    }
    if (request == RIL_REQUEST_SMS_ACKNOWLEDGE) {
        completed(token, jr_sms_ack(data, length) ? RIL_E_GENERIC_FAILURE : RIL_E_SUCCESS, NULL, 0); return;
    }
    if (request == RIL_REQUEST_REPORT_SMS_MEMORY_STATUS) {
        completed(token, jr_sms_memory(data, length) ? RIL_E_GENERIC_FAILURE : RIL_E_SUCCESS, NULL, 0); return;
    }
    if (request == RIL_REQUEST_GET_CURRENT_CALLS) {
        RIL_Call calls[JASON_MAX_CALLS], *list[JASON_MAX_CALLS]; size_t count;
        char numbers[JASON_MAX_CALLS * 2][82];
        if (current_calls(calls, list, numbers, &count)) {
            /* Never make a malformed reply look like an empty/reset modem. */
            completed(token, RIL_E_GENERIC_FAILURE, NULL, 0); return;
        }
        completed(token, RIL_E_SUCCESS, count ? list : NULL, count * sizeof(list[0])); return;
    }
    if (request == RIL_REQUEST_QUERY_NETWORK_SELECTION_MODE) {
        struct jq_reply reply; const unsigned char *p; size_t n; int selection;
        if (jq_query(3, 0x34, NULL, 0, &reply)) goto unavailable;
        p = jq_tlv(&reply, 0x16, &n);
        if (!p || n != 1 || p[0] > 1) goto unavailable;
        selection = p[0]; /* QMI and RIL both use 0=automatic, 1=manual. */
        completed(token, RIL_E_SUCCESS, &selection, sizeof(selection)); return;
    }
    if (request == RIL_REQUEST_SCREEN_STATE) {
        /* Advisory reporting preference, no modem state is changed. */
        completed(token, RIL_E_SUCCESS, NULL, 0); return;
    }
    if (request == RIL_REQUEST_RADIO_POWER) {
        int failed, data_failed = 0;
        if (!data || length != sizeof(int) || (*(int *)data != 0 && *(int *)data != 1)) {
            completed(token, RIL_E_GENERIC_FAILURE, NULL, 0); return;
        }
        /* Serialize data teardown before power-off. An uncertain STOP keeps
         * its owner blocked rather than resetting it into a false empty list. */
        if (!*(int *)data) data_failed = jd_shutdown();
        failed = jq_set_power(*(int *)data);
        failed = failed || data_failed;
        if (!failed && !*(int *)data) clear_voice_state();
        completed(token, failed ? RIL_E_GENERIC_FAILURE : RIL_E_SUCCESS, NULL, 0);
        return;
    }
    if (request == RIL_REQUEST_GET_SIM_STATUS) {
        RIL_CardStatus_v6 status; char aid[65];
        if (card_status(&status, aid)) goto unavailable;
        completed(token, RIL_E_SUCCESS, &status, sizeof(status)); return;
    }
    if (request == RIL_REQUEST_GET_IMEI || request == RIL_REQUEST_GET_IMEISV) {
        struct jq_reply reply; const unsigned char *p; size_t n; char identity[16];
        unsigned tag = request == RIL_REQUEST_GET_IMEI ? 0x11 : 0x13;
        size_t digits = request == RIL_REQUEST_GET_IMEI ? 15 : 2;
        if (jq_query(2, 0x25, NULL, 0, &reply)) goto unavailable;
        p = jq_tlv(&reply, tag, &n);
        if (p && n == digits) {
            memcpy(identity, p, n); identity[n] = 0;
            if (strspn(identity, "0123456789") == n) {
                completed(token, RIL_E_SUCCESS, identity, n + 1); return;
            }
        }
        completed(token, RIL_E_GENERIC_FAILURE, NULL, 0); return;
    }
    if (request == RIL_REQUEST_BASEBAND_VERSION) {
        struct jq_reply reply; const unsigned char *p; size_t n; char version[128];
        if (jq_query(2, 0x23, NULL, 0, &reply)) goto unavailable;
        p = jq_tlv(&reply, 1, &n);
        if (!p || !n || n >= sizeof(version)) goto unavailable;
        for (size_t i = 0; i < n; ++i) if (p[i] < 32 || p[i] > 126) goto unavailable;
        memcpy(version, p, n); version[n] = 0;
        completed(token, RIL_E_SUCCESS, version, n + 1); return;
    }
    if (request == RIL_REQUEST_SIGNAL_STRENGTH) {
        RIL_SignalStrength_v8 signal;
        if (signal_strength(&signal)) goto unavailable;
        completed(token, RIL_E_SUCCESS, &signal, sizeof(signal)); return;
    }
    if (network(&net)) goto unavailable;
    if (request == RIL_REQUEST_OPERATOR) {
        char *numeric = net.numeric[0] ? net.numeric : NULL;
        char *name = net.name[0] ? net.name : numeric;
        /* Missing PLMN is null, not an empty string that KitKat slices as MCC. */
        char *values[] = {name, name, numeric};
        completed(token, RIL_E_SUCCESS, values, sizeof(values)); return;
    }
    if (request == RIL_REQUEST_VOICE_RADIO_TECH) {
        int tech = (int)net.technology;
        completed(token, RIL_E_SUCCESS, &tech, sizeof(tech)); return;
    }
    if (request == RIL_REQUEST_VOICE_REGISTRATION_STATE || request == RIL_REQUEST_DATA_REGISTRATION_STATE) {
        char state[12], technology[12];
        char *values[] = {state, NULL, NULL, technology, "-1", "1"};
        unsigned registration = net.registration;
        unsigned attached = request == RIL_REQUEST_VOICE_REGISTRATION_STATE ? net.cs : net.ps;
        if (registration == 1 && attached != 1) registration = 0;
        if (registration == 1 && net.roaming == 0) registration = 5;
        snprintf(state, sizeof(state), "%u", registration);
        snprintf(technology, sizeof(technology), "%u", net.technology);
        completed(token, RIL_E_SUCCESS, values,
                  (request == RIL_REQUEST_DATA_REGISTRATION_STATE ? 6 : 4) * sizeof(char *)); return;
    }
unavailable:
    completed(token, RIL_E_RADIO_NOT_AVAILABLE, NULL, 0);
}

static void poll_state(void *unused)
{
    struct timeval again = {5, 0};
    static struct jq_sim previous_sim;
    static struct jq_network previous_network;
    static RIL_SignalStrength_v8 previous_signal;
    static int had_sim = -1, had_network = -1, had_signal = -1;
    static unsigned activation_attempts;
    static unsigned ims_tick;
    struct jq_reply reply;
    struct jq_sim sim;
    struct jq_network net;
    RIL_SignalStrength_v8 signal;
    int mode = jq_mode(), valid;
    RIL_RadioState next = mode < 0 ? RADIO_STATE_UNAVAILABLE : mode == 0 ? RADIO_STATE_ON : RADIO_STATE_OFF;
    (void)unused;
    if (mode == 0) jr_sms_start(environment);
    /* Metadata only, about once per 30 seconds. State-change events request
     * a refresh; request112 still gates the unimplemented IMS SMS path. */
    if (mode == 0) {
        if (!(ims_tick++ % 6) && ji_poll() > 0)
            environment->OnUnsolicitedResponse(RIL_UNSOL_RESPONSE_IMS_NETWORK_STATE_CHANGED, NULL, 0);
    }
    else { ims_tick = 0; clear_voice_state(); }
    if (next != radio_state) {
        if (next != RADIO_STATE_ON) (void)jd_shutdown();
        radio_state = next;
        environment->OnUnsolicitedResponse(RIL_UNSOL_RESPONSE_RADIO_STATE_CHANGED, NULL, 0);
    }
    valid = !jq_query(11, 0x2f, NULL, 0, &reply) && !jq_sim_parse(&reply, &sim);
    if (valid && mode == 0 && sim.slot && sim.primary == 0xffff &&
        sim.app_type == 2 && sim.app_state == 1 && activation_attempts < 3) {
        ++activation_attempts; (void)jq_activate(&sim);
    }
    if (valid != had_sim || (valid && memcmp(&sim, &previous_sim, sizeof(sim)))) {
        if (valid) previous_sim = sim;
        had_sim = valid;
        environment->OnUnsolicitedResponse(RIL_UNSOL_RESPONSE_SIM_STATUS_CHANGED, NULL, 0);
    }
    valid = !network(&net);
    if (valid != had_network || (valid && memcmp(&net, &previous_network, sizeof(net)))) {
        if (valid) {
#ifdef ANDROID
            __android_log_print(ANDROID_LOG_INFO, "jason-nas",
                "serving system registration=%u cs_attach=%u ps_attach=%u ril_rat=%u",
                net.registration, net.cs, net.ps, net.technology);
#endif
            previous_network = net;
        }
        had_network = valid;
        environment->OnUnsolicitedResponse(RIL_UNSOL_RESPONSE_VOICE_NETWORK_STATE_CHANGED, NULL, 0);
    }
    valid = !signal_strength(&signal);
    if (valid && (had_signal != 1 || memcmp(&signal, &previous_signal, sizeof(signal)))) {
        environment->OnUnsolicitedResponse(RIL_UNSOL_SIGNAL_STRENGTH, &signal, sizeof(signal));
        previous_signal = signal;
    }
    had_signal = valid;
    if (mode == 0) {
        struct jd_call call; size_t count;
        if (jd_poll(&call, &count) > 0)
            environment->OnUnsolicitedResponse(RIL_UNSOL_DATA_CALL_LIST_CHANGED,
                count ? &call.ril : NULL, count * sizeof(call.ril));
    }
    environment->RequestTimedCallback(poll_state, NULL, &again);
}

static void poll_calls(void *unused)
{
    struct timeval again = {2, 0};
    static unsigned char previous[1 + JASON_MAX_CALLS * 88];
    static int had_calls;
    unsigned char current[sizeof(previous)] = {0};
    RIL_Call calls[JASON_MAX_CALLS], *list[JASON_MAX_CALLS]; size_t count;
    char numbers[JASON_MAX_CALLS * 2][82];
    (void)unused;
    if (radio_state == RADIO_STATE_ON && !current_calls(calls, list, numbers, &count)) {
        current[0] = count;
        for (size_t i = 0; i < count; ++i) {
            unsigned char *key = current + 1 + i * 88;
            key[0] = list[i]->index; key[1] = list[i]->state;
            key[2] = list[i]->isMpty; key[3] = list[i]->isMT;
            key[4] = list[i]->numberPresentation; key[5] = list[i]->toa;
            if (list[i]->number) memcpy(key + 6, list[i]->number, strlen(list[i]->number));
        }
        if (!had_calls || memcmp(current, previous, sizeof(current))) {
            memcpy(previous, current, sizeof(previous)); had_calls = 1;
            environment->OnUnsolicitedResponse(RIL_UNSOL_RESPONSE_CALL_STATE_CHANGED, NULL, 0);
        }
    }
    /* Query errors never synthesize an idle/disconnected transition. */
    environment->RequestTimedCallback(poll_calls, NULL, &again);
}

static void cancel(RIL_Token token) { (void)token; }
static const char *version(void) { return "jason-qmi-telephony/0.5.5"; }
static const RIL_RadioFunctions callbacks = {
    RIL_VERSION, on_request, current_state, supports, cancel, version
};

const RIL_RadioFunctions *RIL_Init(const struct RIL_Env *env, int argc, char **argv)
{
    struct timeval first = {1, 0};
    (void)argc; (void)argv;
    environment = env;
    env->RequestTimedCallback(poll_state, NULL, &first);
    env->RequestTimedCallback(poll_calls, NULL, &first);
    return &callbacks;
}
