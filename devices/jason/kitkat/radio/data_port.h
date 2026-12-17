#ifndef JASON_DATA_PORT_H
#define JASON_DATA_PORT_H
#include "wds.h"
struct jdp_port {
    struct jq_link link;
    unsigned endpoint, consumer, producer, owned, uncertain;
    unsigned restore_format;
    struct jw_flag raw_ip, ul_aggregation, dl_aggregation;
};
/* Manual isolated test only; refuses an already configured WDA endpoint.
 * No WDA SET, data-format ioctl, route, APN or NV write. */
int jdp_open(struct jdp_port *, struct jw_error *);
int jdp_close(struct jdp_port *, struct jw_error *);
/* Explicit packet-test mode only. Negotiate QMAPv1 without aggregation
 * on this owned idle DPM endpoint; close restores its original 2/0/0. */
int jdp_qmap(struct jdp_port *, struct jw_error *);
#endif
