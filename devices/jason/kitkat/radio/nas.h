#ifndef JASON_NAS_H
#define JASON_NAS_H
#include <stdint.h>
#include "qmi.h"

struct jn_ims_pref {
    unsigned known;
    unsigned sys_mode;
    uint64_t call_types;
};

/* NAS GET_IMS_PREF_STATUS (0x73), response decoding and read-only query. */
int jn_parse_ims_pref(const struct jq_reply *, struct jn_ims_pref *);
int jn_read_ims_pref(struct jn_ims_pref *);

struct jn_lte_service {
    /* Optional NAS values use -1 when the corresponding TLV is absent. */
    int status, true_status, ims_voice_support, voice_domain;
};

/* NAS GET_SYS_INFO (0x4d); these values describe service, not IMS registration. */
int jn_parse_lte_service(const struct jq_reply *, struct jn_lte_service *);
int jn_read_lte_service(struct jn_lte_service *);

enum jn_network_mode {
    JN_NETWORK_WCDMA_PREFERRED,
    JN_NETWORK_GSM_ONLY,
    JN_NETWORK_LTE_GSM_WCDMA
};

/* Read the allowed RATs, not the currently registered RAT or operator selection. */
int jn_read_network_mode(enum jn_network_mode *);
int jn_set_network_mode(enum jn_network_mode);
#endif
