#ifndef JASON_VOICE_H
#define JASON_VOICE_H
#include "qmi.h"
/* Single primary subscription, serialized persistent VOICE client.
 * Never originates a call except through an explicit caller's DIAL request. */
int jv_query(unsigned message, const unsigned char *, size_t, struct jq_reply *);
int jv_last_call_failure(void);
void jv_clear_call_failure(void);
#endif
