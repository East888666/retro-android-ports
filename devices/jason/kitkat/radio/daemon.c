/* Init supplies control sockets. Root is currently needed for the private
 * MSM IPC debugfs registry; this development daemon runs no vendor RIL code.
 */
#include <telephony/ril.h>
#include <android/log.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <cutils/properties.h>

extern void RIL_register(const RIL_RadioFunctions *callbacks);
extern void RIL_startEventLoop(void);
extern void RIL_onRequestComplete(RIL_Token, RIL_Errno, void *, size_t);
extern void RIL_onUnsolicitedResponse(int, const void *, size_t);
extern void RIL_requestTimedCallback(RIL_TimedCallback, void *, const struct timeval *);
extern const RIL_RadioFunctions *RIL_Init(const struct RIL_Env *, int, char **);
#ifdef JASON_IMS_DONOR
extern int jason_ims_donor_start(void);
extern int jason_dcm_start(void);
extern int jason_datad_start(unsigned enabled);
#endif

int main(int argc, char **argv)
{
    static const struct RIL_Env env = {
        RIL_onRequestComplete, RIL_onUnsolicitedResponse, RIL_requestTimedCallback
    };
    const RIL_RadioFunctions *callbacks;
    RIL_startEventLoop(); callbacks = RIL_Init(&env, argc, argv);
    if (!callbacks) return 1;
    RIL_register(callbacks);
#ifdef JASON_IMS_DONOR
    if (jason_ims_donor_start()) return 1;
    if (jason_dcm_start())
        __android_log_print(ANDROID_LOG_ERROR, "jason-dcm",
                            "DCM listener thread could not start; RIL remains available");
    {
        char enabled[PROPERTY_VALUE_MAX];
        property_get("ro.jason.ims.datad", enabled, "false");
        if (jason_datad_start(!strcmp(enabled, "true")))
            __android_log_print(ANDROID_LOG_ERROR, "jason-ims-datad",
                                "ims_datad listener did not start errno=%d", errno);
    }
#endif
    for (;;) pause();
}
