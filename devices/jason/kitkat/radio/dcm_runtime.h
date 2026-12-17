#ifndef JASON_DCM_RUNTIME_H
#define JASON_DCM_RUNTIME_H
#include <netinet/in.h>
int jason_dcm_start(void);
int jason_dcm_get_link_local(struct in6_addr *address, unsigned wait_seconds);
#endif
