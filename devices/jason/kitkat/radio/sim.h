#ifndef JASON_RIL_SIM_H
#define JASON_RIL_SIM_H
#include <stddef.h>
#include <telephony/ril.h>
/* 0=card result, -1=invalid/transport failure, -2=unsupported write/PIN command. */
int jr_sim_io(const RIL_SIM_IO_v6 *, RIL_SIM_IO_Response *, char *, size_t);
int jr_imsi(const char *, char *, size_t);
#endif
