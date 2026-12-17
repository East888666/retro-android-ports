#ifndef JASON_RADIO_DATA_H
#define JASON_RADIO_DATA_H
#include <telephony/ril.h>
#include "wds.h"
/* Caller-owned backing buffers remain alive throughout the RIL callback. */
struct jd_call {
    RIL_Data_Call_Response_v6 ril;
    char type[8], ifname[16], addresses[80], dnses[96], gateways[48];
};
int jd_setup(const void *, size_t, struct jd_call *);
/* DCM and KitKat share the same in-process WDS owner. These leases let a
 * DCM PDP request reuse an IMS bearer and release it independently. */
int jd_dcm_setup(unsigned profile, unsigned family, struct jd_call *);
int jd_dcm_deactivate(unsigned cid);
/* Socket teardown: an already-disconnected lease is also clean. */
int jd_dcm_cleanup(void);
/* DPL uses a separate modem-local WDS client on the shared DPM transport. */
struct jd_modem_link {
    char ifname[16];
    unsigned char ipv6[16];
};
int jd_datad_acquire(struct jd_modem_link *);
int jd_datad_release(void);
int jd_list(struct jd_call *, size_t *);
int jd_deactivate(const void *, size_t);
int jd_shutdown(void);
int jd_last_failure(void);
/* Poll returns 1 for an observed transition, 0 for unchanged, -1 for unknown. */
int jd_poll(struct jd_call *, size_t *);
/* Native interface configuration only; no routing, DNS property or packets. */
int jd_configure(const struct jw_runtime *);
int jd_idle(void);
int jd_lock(void);
void jd_unlock(int);
void jd_log(const char *, ...);
#endif
