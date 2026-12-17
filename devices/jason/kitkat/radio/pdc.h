#ifndef JASON_PDC_H
#define JASON_PDC_H
#include "qmi.h"
#include <stddef.h>
#define JP_PDC_ID_MAX 255
enum jp_pdc_failure {
    JP_PDC_FAILURE_NONE = 0,
    JP_PDC_FAILURE_LINK_OPEN,
    JP_PDC_FAILURE_QMI_EXCHANGE,
    JP_PDC_FAILURE_REPLY_FORMAT,
    JP_PDC_FAILURE_RESULT_TLV,
    JP_PDC_FAILURE_QMI_RESULT,
    JP_PDC_FAILURE_TOKEN,
    JP_PDC_FAILURE_INDICATION_INVALID,
    JP_PDC_FAILURE_INDICATION_WAIT,
    JP_PDC_FAILURE_INDICATION_RESULT
};
struct jp_pdc_selected {
    unsigned qmi_result, qmi_error;
    unsigned indication_result;
    unsigned pdc_indications_seen, token_mismatches;
    unsigned last_token_known, last_token;
    enum jp_pdc_failure failure;
    enum jq_failure transport_failure;
    int system_error;
    int active_known;
    size_t active_size;
    unsigned char active_id[JP_PDC_ID_MAX];
    int pending_known;
    size_t pending_size;
    unsigned char pending_id[JP_PDC_ID_MAX];
};
const char *jp_pdc_failure_name(enum jp_pdc_failure failure);
int jp_parse_selected_indication(const struct jq_reply *, unsigned,
                                 struct jp_pdc_selected *);
int jp_read_selected_config(struct jp_pdc_selected *);
#endif
