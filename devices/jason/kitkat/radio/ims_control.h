#ifndef JASON_IMS_CONTROL_H
#define JASON_IMS_CONTROL_H
#include "qmi.h"
#include "imss.h"
/* Manual control session, independent of the resident RIL and its IMSA link.
 * A bounded IMS off/on edge asks the modem registration manager to retry.
 * Accepted QMI commands are never interpreted as network registration. */
struct jic_session {
    struct jq_link imsa, imss;
    struct jis_status before, after;
    unsigned opened, attempted, accepted, confirmed, disabled, restored;
    unsigned imsa_indications, imss_indications;
    unsigned registration_known, registration, pdp_known, pdp;
    unsigned last_service, last_message, last_result, last_error;
};
void jic_init(struct jic_session *);
int jic_open(struct jic_session *);
/* Request one guarded IMS registration edge; never retries an uncertain SET. */
int jic_start(struct jic_session *);
/* Restore IMS=1 only when a prior edge may have stopped after the disable SET. */
int jic_restore(struct jic_session *);
int jic_sample(struct jic_session *);
int jic_poll(struct jic_session *);
void jic_close(struct jic_session *);
#endif
