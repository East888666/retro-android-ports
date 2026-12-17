#ifndef JASON_IMS_IPA_H
#define JASON_IMS_IPA_H
#include "data_port.h"
#include "rmnet.h"
int jip_initialize(const struct jrn_state *, const struct jdp_port *);
/* Link flags only. Caller must own topology, DPM and WDS. No routes/packets. */
int jip_register_local(const struct jrn_state *);
int jip_set_up(const char *, int);
int jip_up(void);
int jip_ping(const struct jw_runtime *);
int jip_down(void);
#endif
