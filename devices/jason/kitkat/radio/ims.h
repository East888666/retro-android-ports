#ifndef JASON_IMS_H
#define JASON_IMS_H
#include <stdint.h>
/* Diagnostic state only; this does not advertise IMS SMS/VoLTE to Android. */
enum ji_registration {
    JI_REG_NOT_REGISTERED = 0,
    JI_REG_REGISTERING = 1,
    JI_REG_REGISTERED = 2,
    JI_REG_LIMITED_REGISTERED = 3
};
struct ji_status {
    unsigned registration, has_sms, sms, has_voice, voice;
    unsigned has_registration_error, registration_error_code;
    unsigned has_registration_network, registration_network;
};
struct ji_pdp_status {
    unsigned has_connected, connected, has_error, error;
};
struct ji_diag {
    unsigned active_query_ok, active_primary_known, active_primary;
    unsigned active_result, active_error;
    unsigned block_query_ok, wwan_known, wlan_known;
    uint64_t wwan_mask, wlan_mask;
    unsigned wwan_pdp_type, wwan_pdp_reason, wwan_reg_reason;
    unsigned wlan_pdp_type, wlan_pdp_reason, wlan_reg_reason;
    unsigned block_result, block_error;
};
int ji_read(struct ji_status *);
int ji_read_pdp(struct ji_pdp_status *);
/* Read-only IMSA active-subscription and WWAN/WLAN block diagnostics. */
int ji_read_diag(struct ji_diag *);
/* Returns 1 when the modem-reported state changed, 0 otherwise. */
int ji_poll(void);
#endif
