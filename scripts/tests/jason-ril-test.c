/* Exercise the actual RIL callback bodies with bounded protocol fixtures. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../devices/jason/kitkat/radio/ril.c"
int jv_query(unsigned m, const unsigned char *p, size_t n, struct jq_reply *r)
{ return jq_query(9, m, p, n, r); }
static int voice_failure = CALL_FAIL_ERROR_UNSPECIFIED;
int jv_last_call_failure(void) { return voice_failure; }
void jv_clear_call_failure(void) { voice_failure = CALL_FAIL_ERROR_UNSPECIFIED; }
static struct ji_status ims_fixture;
int ji_read(struct ji_status *out) { *out = ims_fixture; return 0; }
int ji_poll(void) { return 0; } /* Call-state fixtures never change IMS state. */
static unsigned backend_calls, data_unsolicited, backend_status, backend_count, backend_shutdown;
static int backend_error;
int jd_setup(const void *p, size_t n, struct jd_call *out)
{
    ++backend_calls;
    if (!p || n != 7 * sizeof(char *) || backend_error) return -1;
    memset(out,0,sizeof(*out));out->ril.status=backend_status;
    out->ril.cid=1;out->ril.active=backend_status?0:2;return 0;
}
int jd_list(struct jd_call *out, size_t *n)
{ memset(out,0,sizeof(*out));out->ril.status=backend_status;*n=backend_count;return backend_error; }
int jd_deactivate(const void *p, size_t n)
{return !p || n!=2*sizeof(char *) || backend_error ? -1 : 0;}
int jd_shutdown(void) { ++backend_shutdown; return 0; }
int jd_last_failure(void) { return PDP_FAIL_ERROR_UNSPECIFIED; }
int jd_poll(struct jd_call *out, size_t *n) { (void)out; *n = 0; return 0; }

static struct jq_reply response;
static unsigned expected_service, expected_message;
static int transport_error, completions, kind;
static unsigned nas_set_calls;
static RIL_Errno expected_error;
static size_t expected_count;
static const RIL_RadioFunctions *functions;
static unsigned command_message, command_id, command_calls, unsolicited_calls;
static int command_error, wrong_id;
static const char *expected_numbers[2];
static const char *expected_identity;
static int expected_pi[2], expected_toa[2];

int jq_query(unsigned service, unsigned message, const unsigned char *p,
             size_t n, struct jq_reply *out)
{
    if (service == 9 && command_message && message == command_message) {
        ++command_calls; assert(p && n >= 4 && p[0] == 1 && !p[2]);
        if (message == 0x20) assert(n == 6 && p[1] == 3 && !memcmp(p + 3, "123", 3));
        else assert(n == 4 && p[1] == 1 && p[3] == command_id);
        memset(out, 0, sizeof(*out)); out->size = 11;
        out->bytes[7] = 0x10; out->bytes[8] = 1; out->bytes[10] = wrong_id ? command_id + 1 : command_id;
        return command_error;
    }
    if (service == 3 && message == 0x33) {
        static const unsigned char set_lte[] = {0x11, 2, 0, 0x1c, 0, 0x17, 1, 0, 0};
        static const unsigned char set_reply[] = {2, 1, 0, 0x33, 0, 7, 0, 2, 4, 0, 0, 0, 0, 0};
        assert(p && n == sizeof(set_lte) && !memcmp(p, set_lte, sizeof(set_lte)));
        memcpy(out->bytes, set_reply, sizeof(set_reply));
        out->size = sizeof(set_reply);
        ++nas_set_calls;
        return 0;
    }
    assert(service == expected_service && message == expected_message);
    assert(!p && !n);
    *out = response;
    return transport_error;
}
int jr_sim_io(const RIL_SIM_IO_v6 *in, RIL_SIM_IO_Response *out, char *text, size_t cap)
{ (void)in; (void)out; (void)text; (void)cap; assert(0); return -1; }
int jr_imsi(const char *aid, char *out, size_t cap)
{ (void)aid; (void)out; (void)cap; assert(0); return -1; }
void jr_sms_start(const struct RIL_Env *env) { (void)env; assert(0); }
int jr_sms_send(const void *data, size_t len, RIL_SMS_Response *out)
{ (void)data; (void)len; (void)out; assert(0); return -1; }
int jr_sms_ack(const void *data, size_t len)
{ (void)data; (void)len; assert(0); return -1; }
int jr_sms_memory(const void *data, size_t len)
{ (void)data; (void)len; assert(0); return -1; }
int jq_mode(void) { assert(0); return -1; }
int jq_set_power(int on) { (void)on; assert(0); return -1; }
int jq_activate(const struct jq_sim *sim) { (void)sim; assert(0); return -1; }

static void complete(RIL_Token t, RIL_Errno error, void *data, size_t size)
{
    (void)t;
    assert(++completions == 1 && error == expected_error);
    if (error) { assert(!data && !size); return; }
    if (kind == 0) {
        RIL_Call **calls = data;
        assert(size == expected_count * sizeof(*calls));
        assert(expected_count ? data != NULL : data == NULL);
        if (expected_count == 2) {
            assert(calls[0]->index == 1 && calls[0]->state == RIL_CALL_ACTIVE);
            assert(calls[1]->index == 3 && calls[1]->state == RIL_CALL_INCOMING);
            assert(calls[0]->isVoice && !calls[0]->isMT && calls[1]->isMT);
            assert(!calls[0]->number && calls[0]->numberPresentation == 2);
            assert(!calls[1]->name && calls[1]->namePresentation == 2);
        }
    } else if (kind == 1) {
        assert(size == sizeof(int) && *(int *)data == (int)expected_count);
    } else if (kind == 2) {
        char **strings = data;
        assert(size == 3 * sizeof(char *));
        assert(!strings[0] && !strings[1] && !strings[2]);
    } else if (kind == 3) {
        RIL_SignalStrength_v8 *s = data;
        assert(size == sizeof(*s));
        assert(s->LTE_SignalStrength.rsrp == 93 && s->LTE_SignalStrength.rsrq == 8);
        assert(s->LTE_SignalStrength.rssnr == 70);
    } else if (kind == 4) { assert(!data && !size); }
    else if (kind == 5) {
        int *state = data;
        assert(state && state[0] == (int)expected_count);
        /* KitKat's actual Java dispatcher unconditionally indexes [1]. */
        assert(size == 2 * sizeof(int));
        assert(state[1] == RADIO_TECH_3GPP);
    }
    else if (kind == 7) {
        assert(size == sizeof(int) && data && *(int *)data == (int)expected_count);
    }
    else if (kind == 8) {
        const RIL_Data_Call_Response_v6 *call=data;
        assert(data && size==sizeof(*call) && call->status==(int)expected_count);
    }
    else if (kind == 9) {
        assert(data && size == strlen(expected_identity) + 1);
        assert(!memcmp(data, expected_identity, size));
    }
    else if (kind == 6) {
        RIL_Call **calls = data;
        assert(expected_count == 2 && size == 2 * sizeof(*calls));
        for (unsigned i = 0; i < 2; ++i) {
            assert(calls[i]->index == (i ? 3 : 1));
            assert(calls[i]->numberPresentation == expected_pi[i]);
            assert(calls[i]->toa == expected_toa[i]);
            if (expected_numbers[i]) {
                assert(calls[i]->number && !strcmp(calls[i]->number, expected_numbers[i]));
            } else assert(!calls[i]->number);
        }
    }
    else assert(0);
}
static void unsolicited(int code, const void *data, size_t size)
{
  if(code==RIL_UNSOL_DATA_CALL_LIST_CHANGED){assert(data && size==sizeof(RIL_Data_Call_Response_v6));++data_unsolicited;return;}
  assert((code == RIL_UNSOL_RESPONSE_CALL_STATE_CHANGED ||
          code == RIL_UNSOL_RESPONSE_IMS_NETWORK_STATE_CHANGED) && !data && !size); ++unsolicited_calls; }
static void schedule(RIL_TimedCallback cb, void *data, const struct timeval *tv)
{ assert(cb && !data && tv && (tv->tv_sec == 1 || tv->tv_sec == 2)); }
static void fresh(unsigned service, unsigned message)
{
    memset(&response, 0, sizeof(response)); response.size = 7;
    expected_service = service; expected_message = message; transport_error = 0;
}
static void append(unsigned tag, const unsigned char *p, size_t n)
{
    assert(response.size + n + 3 <= sizeof(response.bytes));
    response.bytes[response.size++] = tag;
    response.bytes[response.size++] = n & 255;
    response.bytes[response.size++] = n >> 8;
    memcpy(response.bytes + response.size, p, n); response.size += n;
}
static void request(int code, int response_kind, RIL_Errno error, size_t count)
{
    completions = 0; kind = response_kind; expected_error = error; expected_count = count;
    assert(functions->supports(code));
    functions->onRequest(code, NULL, 0, NULL); assert(completions == 1);
}

int main(void)
{
    static const struct RIL_Env env = {complete, unsolicited, schedule};
    unsigned char idle[] = {0}, mode[] = {0};
    unsigned char calls[] = {2, 3, 2, 0, 2, 4, 0, 0, 1, 3, 0, 1, 4, 0, 0};
    unsigned char too_many[] = {33};
    unsigned char serving[] = {2, 1, 1, 2, 0};
    unsigned char lte[] = {0xcd, 0xf8, 0xa3, 0xff, 70, 0};
    functions = RIL_Init(&env, 0, NULL);
    {
        const unsigned char success[] = {0, 0, 0, 0};
        const unsigned char lte_rats[] = {0x1c, 0};
        int preference = PREF_NET_TYPE_LTE_GSM_WCDMA;
        fresh(3, 0x34); append(2, success, sizeof(success));
        append(0x11, lte_rats, sizeof(lte_rats));
        response.bytes[0] = 2;
        response.bytes[1] = 1;
        response.bytes[3] = 0x34;
        response.bytes[5] = response.size - 7;
        request(RIL_REQUEST_GET_PREFERRED_NETWORK_TYPE, 1, RIL_E_SUCCESS, preference);
        assert(functions->supports(RIL_REQUEST_SET_PREFERRED_NETWORK_TYPE));
        completions = 0; kind = 4; expected_error = RIL_E_SUCCESS;
        functions->onRequest(RIL_REQUEST_SET_PREFERRED_NETWORK_TYPE,
                             &preference, sizeof(preference), NULL);
        assert(completions == 1 && nas_set_calls == 1);
        completions = 0; expected_error = RIL_E_GENERIC_FAILURE;
        functions->onRequest(RIL_REQUEST_SET_PREFERRED_NETWORK_TYPE,
                             &preference, 1, NULL);
        assert(completions == 1 && nas_set_calls == 1);
        preference = PREF_NET_TYPE_GSM_WCDMA_CDMA_EVDO_AUTO;
        completions = 0; expected_error = RIL_E_REQUEST_NOT_SUPPORTED;
        functions->onRequest(RIL_REQUEST_SET_PREFERRED_NETWORK_TYPE,
                             &preference, sizeof(preference), NULL);
        assert(completions == 1 && nas_set_calls == 1);
    }
    {
        static const unsigned char imei[] = "004401234567890";
        static const unsigned char sv[] = "03";
        static const unsigned char bad_imei[] = "004401234x67890";
        fresh(2, 0x25); append(0x11, imei, sizeof(imei) - 1);
        append(0x13, sv, sizeof(sv) - 1);
        expected_identity = (const char *)imei;
        request(RIL_REQUEST_GET_IMEI, 9, RIL_E_SUCCESS, 0);
        expected_identity = (const char *)sv;
        request(RIL_REQUEST_GET_IMEISV, 9, RIL_E_SUCCESS, 0);
        fresh(2, 0x25); append(0x11, imei, sizeof(imei) - 1);
        request(RIL_REQUEST_GET_IMEISV, 9, RIL_E_GENERIC_FAILURE, 0);
        expected_identity = (const char *)imei;
        request(RIL_REQUEST_GET_IMEI, 9, RIL_E_SUCCESS, 0);
        fresh(2, 0x25); append(0x11, imei, sizeof(imei) - 2);
        request(RIL_REQUEST_GET_IMEI, 9, RIL_E_GENERIC_FAILURE, 0);
        fresh(2, 0x25); append(0x11, bad_imei, sizeof(bad_imei) - 1);
        request(RIL_REQUEST_GET_IMEI, 9, RIL_E_GENERIC_FAILURE, 0);
        transport_error = 1;
        request(RIL_REQUEST_GET_IMEI, 9, RIL_E_RADIO_NOT_AVAILABLE, 0);
    }
    fresh(9, 0x2f); append(0x10, idle, 1);
    request(RIL_REQUEST_GET_CURRENT_CALLS, 0, RIL_E_SUCCESS, 0);
    fresh(9, 0x2f); append(0x10, calls, sizeof(calls));
    request(RIL_REQUEST_GET_CURRENT_CALLS, 0, RIL_E_SUCCESS, 2);
    /* Remote identities are keyed by modem ID, independent of array order.
     * Synthetic numbers only; never use a real subscriber in a fixture. */
    {
        unsigned char remote[] = {2, 3,0,3,'4','5','6', 1,0,4,'+','1','2','3'};
        expected_numbers[0] = "+123"; expected_numbers[1] = "456";
        expected_pi[0] = expected_pi[1] = 0;
        expected_toa[0] = 145; expected_toa[1] = 129;
        fresh(9, 0x2f); append(0x10, calls, sizeof(calls));
        append(0x11, remote, sizeof(remote));
        request(RIL_REQUEST_GET_CURRENT_CALLS, 6, RIL_E_SUCCESS, 2);
        /* Every truncated variable-length number array must fail, not idle. */
        for (size_t n = 0; n < sizeof(remote); ++n) {
            fresh(9, 0x2f); append(0x10, calls, sizeof(calls)); append(0x11, remote, n);
            request(RIL_REQUEST_GET_CURRENT_CALLS, 6, RIL_E_GENERIC_FAILURE, 0);
        }
        remote[7] = 3; /* duplicate identity ID */
        fresh(9, 0x2f); append(0x10, calls, sizeof(calls)); append(0x11, remote, sizeof(remote));
        request(RIL_REQUEST_GET_CURRENT_CALLS, 6, RIL_E_GENERIC_FAILURE, 0);
        remote[7] = 255; /* unmatched ID must not index number storage */
        fresh(9, 0x2f); append(0x10, calls, sizeof(calls)); append(0x11, remote, sizeof(remote));
        request(RIL_REQUEST_GET_CURRENT_CALLS, 6, RIL_E_GENERIC_FAILURE, 0);
        remote[7] = 1; remote[2] = 3; /* reserved presentation */
        fresh(9, 0x2f); append(0x10, calls, sizeof(calls)); append(0x11, remote, sizeof(remote));
        request(RIL_REQUEST_GET_CURRENT_CALLS, 6, RIL_E_GENERIC_FAILURE, 0);
        remote[2] = 0; remote[4] = 0; /* embedded NUL */
        fresh(9, 0x2f); append(0x10, calls, sizeof(calls)); append(0x11, remote, sizeof(remote));
        request(RIL_REQUEST_GET_CURRENT_CALLS, 6, RIL_E_GENERIC_FAILURE, 0);
        remote[4] = '4'; remote[3] = 82; /* IDL maximum is 81 */
        fresh(9, 0x2f); append(0x10, calls, sizeof(calls)); append(0x11, remote, sizeof(remote));
        request(RIL_REQUEST_GET_CURRENT_CALLS, 6, RIL_E_GENERIC_FAILURE, 0);
    }
    {
        unsigned char private[] = {2, 3,1,3,'4','5','6', 1,2,3,'1','2','3'};
        expected_numbers[0] = expected_numbers[1] = NULL;
        expected_pi[0] = 2; expected_pi[1] = 1;
        expected_toa[0] = expected_toa[1] = 129;
        fresh(9, 0x2f); append(0x10, calls, sizeof(calls)); append(0x11, private, sizeof(private));
        request(RIL_REQUEST_GET_CURRENT_CALLS, 6, RIL_E_SUCCESS, 2);
        private[2] = 4; expected_pi[1] = 3; expected_numbers[1] = "456";
        fresh(9, 0x2f); append(0x10, calls, sizeof(calls)); append(0x11, private, sizeof(private));
        request(RIL_REQUEST_GET_CURRENT_CALLS, 6, RIL_E_SUCCESS, 2);
    }
    /* A high valid modem ID must be correlated, never used as an array index. */
    {
        RIL_Call parsed[JASON_MAX_CALLS], *list[JASON_MAX_CALLS];
        char numbers[JASON_MAX_CALLS * 2][82]; size_t count;
        unsigned char high[] = {1,255,3,0,1,4,0,0};
        unsigned char remote[85] = {1,255,0,81}; memset(remote + 4, '1', 81);
        fresh(9, 0x2f); append(0x10, high, sizeof(high)); append(0x11, remote, sizeof(remote));
        assert(!current_calls(parsed, list, numbers, &count) && count == 1);
        assert(list[0]->index == 255 && strlen(list[0]->number) == 81);
        high[2] = 9; /* identity for an explicitly ended call is valid but omitted */
        fresh(9, 0x2f); append(0x10, high, sizeof(high)); append(0x11, remote, sizeof(remote));
        assert(!current_calls(parsed, list, numbers, &count) && count == 0);
    }
    for (size_t n = 0; n < sizeof(calls); ++n) {
        fresh(9, 0x2f); append(0x10, calls, n);
        request(RIL_REQUEST_GET_CURRENT_CALLS, 0, RIL_E_GENERIC_FAILURE, 0);
    }
    calls[8] = 3; /* Duplicate modem call IDs must not become two calls. */
    fresh(9, 0x2f); append(0x10, calls, sizeof(calls));
    request(RIL_REQUEST_GET_CURRENT_CALLS, 0, RIL_E_GENERIC_FAILURE, 0);
    calls[8] = 1; calls[2] = 0;
    fresh(9, 0x2f); append(0x10, calls, sizeof(calls));
    request(RIL_REQUEST_GET_CURRENT_CALLS, 0, RIL_E_GENERIC_FAILURE, 0);
    fresh(9, 0x2f); append(0x10, too_many, sizeof(too_many));
    request(RIL_REQUEST_GET_CURRENT_CALLS, 0, RIL_E_GENERIC_FAILURE, 0);
    fresh(9, 0x2f);
    request(RIL_REQUEST_GET_CURRENT_CALLS, 0, RIL_E_GENERIC_FAILURE, 0);
    transport_error = -1;
    request(RIL_REQUEST_GET_CURRENT_CALLS, 0, RIL_E_GENERIC_FAILURE, 0);
    for (unsigned i = 0; i <= 2; ++i) {
        mode[0] = i; fresh(3, 0x34); append(0x16, mode, 1);
        request(RIL_REQUEST_QUERY_NETWORK_SELECTION_MODE, 1,
                i < 2 ? RIL_E_SUCCESS : RIL_E_RADIO_NOT_AVAILABLE, i);
    }
    fresh(3, 0x34);
    request(RIL_REQUEST_QUERY_NETWORK_SELECTION_MODE, 1, RIL_E_RADIO_NOT_AVAILABLE, 0);
    fresh(3, 0x24); append(1, serving, sizeof(serving));
    request(RIL_REQUEST_OPERATOR, 2, RIL_E_SUCCESS, 0);
    fresh(3, 0x4f); append(0x14, lte, sizeof(lte));
    request(RIL_REQUEST_SIGNAL_STRENGTH, 3, RIL_E_SUCCESS, 0);
    assert(functions->supports(RIL_REQUEST_DIAL));
    assert(functions->supports(RIL_REQUEST_LAST_CALL_FAIL_CAUSE));
    request(RIL_REQUEST_LAST_CALL_FAIL_CAUSE, 1, RIL_E_SUCCESS, CALL_FAIL_ERROR_UNSPECIFIED);
    voice_failure = CALL_FAIL_BUSY;
    request(RIL_REQUEST_LAST_CALL_FAIL_CAUSE, 1, RIL_E_SUCCESS, CALL_FAIL_BUSY);
    completions = 0; expected_error = RIL_E_GENERIC_FAILURE;
    functions->onRequest(RIL_REQUEST_LAST_CALL_FAIL_CAUSE, &voice_failure, sizeof(voice_failure), NULL);
    assert(completions == 1);
    clear_voice_state();
    request(RIL_REQUEST_LAST_CALL_FAIL_CAUSE, 1, RIL_E_SUCCESS, CALL_FAIL_ERROR_UNSPECIFIED);
    assert(functions->supports(RIL_REQUEST_IMS_REGISTRATION_STATE));
    assert(functions->supports(RIL_REQUEST_LAST_DATA_CALL_FAIL_CAUSE));
    {
        completions = 0; kind = 7; expected_error = RIL_E_SUCCESS;
        expected_count = PDP_FAIL_ERROR_UNSPECIFIED;
        functions->onRequest(RIL_REQUEST_LAST_DATA_CALL_FAIL_CAUSE, NULL, 0, NULL);
        assert(completions == 1);
    }
    memset(&ims_fixture, 0, sizeof(ims_fixture)); ims_fixture.registration = 0;
    request(RIL_REQUEST_IMS_REGISTRATION_STATE, 5, RIL_E_SUCCESS, 0);
    ims_fixture.registration = JI_REG_REGISTERING;
    request(RIL_REQUEST_IMS_REGISTRATION_STATE, 5, RIL_E_SUCCESS, 0);
    ims_fixture.registration = JI_REG_REGISTERED;
    request(RIL_REQUEST_IMS_REGISTRATION_STATE, 5, RIL_E_SUCCESS, 0);
    ims_fixture.has_sms = 1; ims_fixture.sms = 2;
    assert(!functions->supports(RIL_REQUEST_IMS_SEND_SMS));
    request(RIL_REQUEST_IMS_REGISTRATION_STATE, 5, RIL_E_SUCCESS, 0);
    ims_fixture.registration = JI_REG_LIMITED_REGISTERED;
    request(RIL_REQUEST_IMS_REGISTRATION_STATE, 5, RIL_E_SUCCESS, 0);
    /* Real call-control callbacks, but only mocked modem endpoints. */
    command_message = 0x20; command_id = 7;
    { RIL_Dial dial; memset(&dial, 0, sizeof(dial)); dial.address = "123";
      completions = 0; kind = 4; expected_error = RIL_E_SUCCESS;
      functions->onRequest(RIL_REQUEST_DIAL, &dial, sizeof(dial), NULL);
      assert(completions == 1 && command_calls == 1);
      {
        unsigned char outgoing[] = {1, 7, 2, 0, 1, 4, 0, 0};
        RIL_Call parsed[JASON_MAX_CALLS], *list[JASON_MAX_CALLS];
        char numbers[JASON_MAX_CALLS * 2][82]; size_t count;
        fresh(9, 0x2f); append(0x10, outgoing, sizeof(outgoing));
        assert(!current_calls(parsed, list, numbers, &count) && count == 1);
        assert(list[0]->index == 7 && list[0]->number &&
               !strcmp(list[0]->number, "123") && list[0]->numberPresentation == 0);
        /* Query failure must neither invent idle nor erase the destination. */
        transport_error = -1;
        assert(current_calls(parsed, list, numbers, &count));
        transport_error = 0;
        assert(!current_calls(parsed, list, numbers, &count) && count == 1);
        assert(list[0]->number && !strcmp(list[0]->number, "123"));
        /* Explicit privacy/unavailable beats the locally cached destination,
         * and a subsequent absent identity must not reveal it again. */
        { unsigned char restricted[] = {1,7,1,0};
          append(0x11, restricted, sizeof(restricted));
          assert(!current_calls(parsed, list, numbers, &count) && count == 1);
          assert(!list[0]->number && list[0]->numberPresentation == 1);
          fresh(9, 0x2f); append(0x10, outgoing, sizeof(outgoing));
          assert(!current_calls(parsed, list, numbers, &count) && count == 1);
          assert(!list[0]->number && list[0]->numberPresentation == 2);
        }
        /* Restore a successful user DIAL for ended-call cleanup. */
        completions = 0;
        functions->onRequest(RIL_REQUEST_DIAL, &dial, sizeof(dial), NULL);
        assert(completions == 1 && command_calls == 2);
        assert(!current_calls(parsed, list, numbers, &count) && count == 1);
        assert(list[0]->number && !strcmp(list[0]->number, "123"));
        outgoing[2] = 9; /* Hangup clears the cached destination by call ID. */
        fresh(9, 0x2f); append(0x10, outgoing, sizeof(outgoing));
        assert(!current_calls(parsed, list, numbers, &count) && count == 0);
        outgoing[2] = 2; outgoing[4] = 2; /* A new incoming call reuses ID 7. */
        fresh(9, 0x2f); append(0x10, outgoing, sizeof(outgoing));
        assert(!current_calls(parsed, list, numbers, &count) && count == 1);
        assert(list[0]->isMT && !list[0]->number && list[0]->numberPresentation == 2);
        outgoing[4] = 1; /* Reused outbound ID also has no stale destination. */
        fresh(9, 0x2f); append(0x10, outgoing, sizeof(outgoing));
        assert(!current_calls(parsed, list, numbers, &count) && count == 1);
        assert(!list[0]->number);
        completions = 0;
        functions->onRequest(RIL_REQUEST_DIAL, &dial, sizeof(dial), NULL);
        assert(completions == 1 && command_calls == 3);
        clear_voice_state(); /* Radio teardown must discard identities. */
        assert(!current_calls(parsed, list, numbers, &count) && count == 1);
        assert(!list[0]->number);
      }
      dial.address = "+"; expected_error = RIL_E_GENERIC_FAILURE; completions = 0;
      functions->onRequest(RIL_REQUEST_DIAL, &dial, sizeof(dial), NULL);
      assert(completions == 1 && command_calls == 3);
      dial.address = "12;3"; completions = 0;
      functions->onRequest(RIL_REQUEST_DIAL, &dial, sizeof(dial), NULL);
      assert(completions == 1 && command_calls == 3);
      dial.address = "123"; dial.clir = 1; completions = 0;
      functions->onRequest(RIL_REQUEST_DIAL, &dial, sizeof(dial), NULL);
      assert(completions == 1 && command_calls == 3);
    }
    { unsigned char incoming[] = {1,7,2,0,2,4,0,0};
      command_message = 0x22; fresh(9, 0x2f); append(0x10, incoming, sizeof(incoming));
      request(RIL_REQUEST_ANSWER, 4, RIL_E_SUCCESS, 0);
      wrong_id = 1; request(RIL_REQUEST_ANSWER, 4, RIL_E_GENERIC_FAILURE, 0); wrong_id = 0;
      command_message = 0x21; request(RIL_REQUEST_UDUB, 4, RIL_E_SUCCESS, 0);
      request(RIL_REQUEST_HANGUP_WAITING_OR_BACKGROUND, 4, RIL_E_SUCCESS, 0);
      command_error = -1; request(RIL_REQUEST_UDUB, 4, RIL_E_GENERIC_FAILURE, 0); command_error = 0;
      radio_state = RADIO_STATE_ON; poll_calls(NULL); assert(unsolicited_calls == 1);
      poll_calls(NULL); assert(unsolicited_calls == 1);
      { unsigned char number[] = {1,7,0,3,'1','2','3'};
        append(0x11, number, sizeof(number)); poll_calls(NULL); assert(unsolicited_calls == 2);
        poll_calls(NULL); assert(unsolicited_calls == 2);
        fresh(9, 0x2f); append(0x10, incoming, sizeof(incoming));
        number[2] = 1; append(0x11, number, sizeof(number));
        poll_calls(NULL); assert(unsolicited_calls == 3);
      }
      fresh(9, 0x2f); transport_error = -1; poll_calls(NULL); assert(unsolicited_calls == 3);
      fresh(9, 0x2f); append(0x10, idle, 1); poll_calls(NULL); assert(unsolicited_calls == 4);
      request(RIL_REQUEST_ANSWER, 4, RIL_E_GENERIC_FAILURE, 0);
    }
    { int id = 7;
      kind = 4; completions = 0; expected_error = RIL_E_SUCCESS;
      functions->onRequest(RIL_REQUEST_HANGUP, &id, sizeof(id), NULL); assert(completions == 1);
      id = 256; completions = 0; expected_error = RIL_E_GENERIC_FAILURE;
      functions->onRequest(RIL_REQUEST_HANGUP, &id, sizeof(id), NULL); assert(completions == 1);
    }
    {
      const char *setup[] = {"16","0","cmnet",NULL,NULL,"0","IP"};
      radio_state = RADIO_STATE_ON; backend_status = 0; backend_error = 0;
      completions = 0; kind = 8; expected_error = RIL_E_SUCCESS; expected_count = 0;
      functions->onRequest(RIL_REQUEST_SETUP_DATA_CALL, setup, sizeof(setup), NULL);
      assert(completions == 1 && backend_calls == 1 && data_unsolicited == 1);
      backend_status = PDP_FAIL_ERROR_UNSPECIFIED; backend_calls = 0;
      completions = 0; kind = 8; expected_count = PDP_FAIL_ERROR_UNSPECIFIED;
      functions->onRequest(RIL_REQUEST_SETUP_DATA_CALL, setup, sizeof(setup), NULL);
      assert(completions == 1 && backend_calls == 1 && data_unsolicited == 1);
      backend_status = 0; backend_count = 1; completions = 0; kind = 8; expected_count = 0;
      functions->onRequest(RIL_REQUEST_DATA_CALL_LIST, NULL, 0, NULL);
      assert(completions == 1);
      const char *down[] = {"1","0"}; completions = 0; kind = 4; expected_error = RIL_E_SUCCESS;
      functions->onRequest(RIL_REQUEST_DEACTIVATE_DATA_CALL, down, sizeof(down), NULL);
      assert(completions == 1);
      backend_error = 1; completions = 0; expected_error = RIL_E_GENERIC_FAILURE;
      functions->onRequest(RIL_REQUEST_DATA_CALL_LIST, NULL, 0, NULL); assert(completions == 1);
    }
    assert(functions->supports(RIL_REQUEST_SIM_IO));
    assert(functions->supports(RIL_REQUEST_GET_IMSI));
    assert(functions->supports(RIL_REQUEST_SEND_SMS));
    puts("PASS actual RIL callbacks: validated calls/remote identities and late-number notifications, selection/null-PLMN and KitKat signal magnitudes; IMS enum states and no IMS-SMS advertisement without request113 transport");
    return 0;
}
