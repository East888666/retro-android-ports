/* Read-only, no RIL event loop/socket and no scheduled power/provision writes.
 * Build with the real radio/{ril,qmi_protocol,qmi_transport}.c for target
 * diagnostics. No subscriber identifiers or cell locations are printed.
 */
#include <telephony/ril.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern const RIL_RadioFunctions *RIL_Init(const struct RIL_Env *, int, char **);
static int requested, failed;

static void complete(RIL_Token token, RIL_Errno error, void *data, size_t size)
{
    (void)token;
    printf("request=%d error=%d bytes=%u", requested, error, (unsigned)size);
    if (requested == RIL_REQUEST_GET_CURRENT_CALLS && !error &&
        !(size % sizeof(RIL_Call *)) && (!size || data)) {
        printf(" calls=%u\n", (unsigned)(size / sizeof(RIL_Call *))); return;
    }
    if (error || !data) { ++failed; puts(""); return; }
    if (requested == RIL_REQUEST_GET_SIM_STATUS && size == sizeof(RIL_CardStatus_v6)) {
        RIL_CardStatus_v6 *s = data;
        printf(" card=%d apps=%d", s->card_state, s->num_applications);
        if (s->num_applications == 1) printf(" app_type=%d app_state=%d", s->applications[0].app_type, s->applications[0].app_state);
    } else if (requested == RIL_REQUEST_SIGNAL_STRENGTH && size == sizeof(RIL_SignalStrength_v8)) {
        RIL_SignalStrength_v8 *s = data;
        printf(" LTE asu=%d rsrp_magnitude=%d rsrq_magnitude=%d snr_tenth_db=%d",
               s->LTE_SignalStrength.signalStrength, s->LTE_SignalStrength.rsrp,
               s->LTE_SignalStrength.rsrq, s->LTE_SignalStrength.rssnr);
    } else if (requested == RIL_REQUEST_IMS_REGISTRATION_STATE && size == 2 * sizeof(int)) {
        const int *state = data;
        printf(" ims_sms_registered=%d family=%d", state[0], state[1]);
        if (state[0] || state[1] != RADIO_TECH_3GPP) ++failed;
    } else if (requested == RIL_REQUEST_OPERATOR) {
        char **values = data;
        printf(" PLMN=%s name=%s", values[2], values[0]);
    } else if (requested == RIL_REQUEST_VOICE_REGISTRATION_STATE || requested == RIL_REQUEST_DATA_REGISTRATION_STATE) {
        char **values = data; printf(" registration=%s RAT=%s", values[0], values[3]);
    } else if (requested == RIL_REQUEST_VOICE_RADIO_TECH && size == sizeof(int)) printf(" RAT=%d", *(int *)data);
    else if (requested == RIL_REQUEST_QUERY_NETWORK_SELECTION_MODE && size == sizeof(int)) printf(" selection=%d", *(int *)data);
    else if (requested == RIL_REQUEST_GET_IMSI) {
        const char *id = data;
        if (size < 7 || size > 16 || id[size - 1]) ++failed;
        else printf(" digits=%u identifier=withheld", (unsigned)size - 1);
    } else if (requested == RIL_REQUEST_SIM_IO && size == sizeof(RIL_SIM_IO_Response)) {
        RIL_SIM_IO_Response *s = data;
        printf(" sw=%02x%02x bytes=%u identifier=withheld", s->sw1, s->sw2,
               s->simResponse ? (unsigned)strlen(s->simResponse) / 2 : 0);
        if (s->sw1 != 0x90 || !s->simResponse || strlen(s->simResponse) != 20) ++failed;
    }
    else if (requested == RIL_REQUEST_BASEBAND_VERSION) printf(" revision_received=yes");
    else ++failed;
    puts("");
}
static void unsolicited(int code, const void *p, size_t size) { (void)code; (void)p; (void)size; ++failed; }
static void schedule(RIL_TimedCallback cb, void *p, const struct timeval *tv) { (void)cb; (void)p; (void)tv; }
int main(int argc, char **argv)
{
    const struct RIL_Env env = {complete, unsolicited, schedule};
    const RIL_RadioFunctions *f;
    int requests[] = {RIL_REQUEST_GET_SIM_STATUS, RIL_REQUEST_OPERATOR,
        RIL_REQUEST_VOICE_REGISTRATION_STATE, RIL_REQUEST_DATA_REGISTRATION_STATE,
        RIL_REQUEST_SIGNAL_STRENGTH, RIL_REQUEST_VOICE_RADIO_TECH, RIL_REQUEST_BASEBAND_VERSION,
        RIL_REQUEST_GET_CURRENT_CALLS, RIL_REQUEST_QUERY_NETWORK_SELECTION_MODE,
        RIL_REQUEST_GET_IMSI, RIL_REQUEST_IMS_REGISTRATION_STATE};
    if (argc != 2 || strcmp(argv[1], "--read-only") || geteuid()) return 2;
    f = RIL_Init(&env, 0, NULL);
    for (unsigned i = 0; i < sizeof(requests) / sizeof(requests[0]); ++i) {
        requested = requests[i]; f->onRequest(requested, NULL, 0, NULL);
    }
    {
        RIL_SIM_IO_v6 in;
        memset(&in, 0, sizeof(in)); in.command = 0xb0; in.fileid = 0x2fe2;
        in.path = "3F00"; in.p3 = 10; requested = RIL_REQUEST_SIM_IO;
        f->onRequest(requested, &in, sizeof(in), NULL);
    }
    printf("read_only_RIL_callback_failures=%d\n", failed);
    return failed ? 1 : 0;
}
