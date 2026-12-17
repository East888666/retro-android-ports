#ifndef JASON_IMSS_H
#define JASON_IMSS_H
#include <stdint.h>

/* IMSS service-enable settings, not provisioning or SIP registration. */
struct jis_flag { unsigned known, value; };
struct jis_status {
    struct jis_flag volte, mobile_data, wifi_calling, ims, sms;
    unsigned network_service_mask_known;
    uint64_t network_service_mask;
};
struct jis_error { unsigned message, result, code; };
int jis_read(struct jis_status *, struct jis_error *);
/* Set only the IMS-enable flag through IMSS and require readback agreement. */
int jis_set_ims_enabled(unsigned enabled, struct jis_error *error);
#endif
