#ifndef JASON_DCM_H
#define JASON_DCM_H
#include "qmi.h"
/* Metadata only. No APN string, address, cookie or subscriber identity logged. */
struct jdc_event {
    unsigned message, error, activation, ims_apn, apn_type, rat, family;
    unsigned profile_default, profile, has_subscription, subscription;
    unsigned has_pdp_id, pdp_id;
    unsigned has_slot, slot, has_instance, instance, has_service_mask;
    unsigned link_address, link_family, link_bytes, link_port_present;
    unsigned app_state, has_bt_request, bt_request;
    unsigned link_recorded, bt_failure_report;
    unsigned has_sequence, sequence;
    uint64_t service_mask;
};
/* Volatile peer metadata, deliberately excluded from diagnostic output.
 * A modem-local address is a peer endpoint, never an AP interface address. */
struct jdc_control {
    unsigned peer_valid, peer_family, peer_port;
    unsigned char peer_address[16];
    unsigned bt_subscribed, has_instance, instance;
};
/* Host control subset only: acknowledge service-status notification and
 * no-Bluetooth-event subscription. Never announces a working PDP or IP path.
 * Returns 0 to drop invalid envelopes, otherwise a QMI response size. */
size_t jdc_response(const unsigned char *, size_t, unsigned char *, size_t,
                    struct jdc_event *);
size_t jdc_control_response(const unsigned char *, size_t, unsigned char *, size_t,
                            struct jdc_event *, struct jdc_control *);
size_t jdc_bt_failure(const struct jdc_control *, unsigned char *, size_t);
size_t jdc_pdp_activate_reply(const unsigned char *, size_t,
                              const struct jdc_event *, unsigned,
                              unsigned char *, size_t);
size_t jdc_pdp_deactivate_reply(const unsigned char *, size_t,
                                const struct jdc_event *, unsigned,
                                unsigned char *, size_t);
size_t jdc_pdp_activate_indication(const struct jdc_event *, unsigned,
                                   unsigned, const char *,
                                   unsigned char *, size_t);
#endif
