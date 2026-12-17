#ifndef JASON_RIL_SMS_H
#define JASON_RIL_SMS_H
#include <telephony/ril.h>
void jr_sms_start(const struct RIL_Env *);
int jr_sms_send(const void *, size_t, RIL_SMS_Response *);
int jr_sms_memory(const void *, size_t);
int jr_sms_ack(const void *, size_t);
#endif
