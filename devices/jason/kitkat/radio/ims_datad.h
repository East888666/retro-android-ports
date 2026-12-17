#ifndef JASON_IMS_DATAD_H
#define JASON_IMS_DATAD_H

#define JASON_DATAD_START_EVENT 1u
#define JASON_DATAD_STOP_EVENT 2u

int jason_datad_start(unsigned enabled);
void jason_datad_notify_service(unsigned event, unsigned success);

#endif
