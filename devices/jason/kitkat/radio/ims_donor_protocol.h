#ifndef JASON_IMS_DONOR_PROTOCOL_H
#define JASON_IMS_DONOR_PROTOCOL_H
#include <stddef.h>
#include <stdint.h>
struct ji_status;

struct jdp_request {
    uint32_t token;
    unsigned type;
    unsigned id;
    unsigned error;
};

/* The frame includes the 4-byte length prefix; payload length is big-endian. */
int jdp_decode_frame(const unsigned char *frame, size_t size,
                     struct jdp_request *request);
/* Return a complete frame length, or zero when output capacity is insufficient. */
size_t jdp_encode_frame(unsigned char *out, size_t capacity,
                        uint32_t token, unsigned type, unsigned id,
                        unsigned error, const unsigned char *body,
                        size_t body_size);
/* Donor exposes only registered/not-registered; uncertain/limited map down. */
unsigned jdp_registration_state(unsigned imsa_state);
/* Decode the donor Registration protobuf body; accepts only states 1/2. */
int jdp_decode_registration_body(const unsigned char *body, size_t size,
                                unsigned *state);
/* Encode the donor service-status snapshot from IMSA-known SMS/voice state. */
size_t jdp_encode_service_status_body(const struct ji_status *status,
                                      unsigned char *out, size_t capacity);
#endif
