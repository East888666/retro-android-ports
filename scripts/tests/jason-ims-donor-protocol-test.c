#include "ims_donor_protocol.h"
#include "ims.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    unsigned char request_frame[] = {
        0,0,0,10, 9, 0x10,1, 0x18,1, 0x0d,0x78,0x56,0x34,0x12
    };
    unsigned char response[128];
    const unsigned char registration[] = {0x08,0x01};
    const unsigned char not_registered[] = {0x08,0x02};
    struct jdp_request request;
    size_t n;
    assert(jdp_decode_frame(request_frame, sizeof(request_frame), &request) == 0);
    assert(request.type == 1 && request.id == 1 && request.token == 0x12345678);
    n = jdp_encode_frame(response, sizeof(response), request.token, 2, 1, 0,
                         registration, sizeof(registration));
    assert(n == 4 + 1 + 11 + sizeof(registration));
    assert(response[0] == 0 && response[1] == 0 && response[2] == 0 &&
           response[3] == n - 4);
    assert(jdp_decode_frame(response, n, &request) == 0);
    assert(request.type == 2 && request.id == 1 && request.token == 0x12345678 &&
           request.error == 0);
    request_frame[3]++; /* declared length must match the actual packet */
    assert(jdp_decode_frame(request_frame, sizeof(request_frame), &request) < 0);
    assert(jdp_decode_frame(request_frame, 4, &request) < 0);
    assert(jdp_registration_state(2) == 1);
    assert(jdp_registration_state(0) == 2);
    assert(jdp_registration_state(1) == 2);
    assert(jdp_registration_state(3) == 2);
    {
        unsigned state = 0;
        assert(jdp_decode_registration_body(registration, sizeof(registration),
                                            &state) == 0 && state == 1);
        assert(jdp_decode_registration_body(not_registered,
                                            sizeof(not_registered),
                                            &state) == 0 && state == 2);
        assert(jdp_decode_registration_body(NULL, 0, &state) < 0);
        assert(jdp_decode_registration_body((const unsigned char[]){0x08,0x03},
                                            2, &state) < 0);
        assert(jdp_decode_registration_body((const unsigned char[]){0x08,0x01,0x10,0x00},
                                            4, &state) == 0 && state == 1);
        assert(jdp_decode_registration_body((const unsigned char[]){0x08,0x01,0x08,0x02},
                                            4, &state) < 0);
    }
    {
        const unsigned char expected[] = {
            0x12,0x10,0x08,0x01,0x18,0x01,0x20,0x01,0x3a,0x08,
            0x08,0x0e,0x10,0x01,0x22,0x02,0x08,0x02,
            0x12,0x10,0x08,0x01,0x18,0x06,0x20,0x00,0x3a,0x08,
            0x08,0x0e,0x10,0x00,0x22,0x02,0x08,0x02
        };
        unsigned char body[128];
        struct ji_status status = { .registration = JI_REG_NOT_REGISTERED,
            .has_sms = 1, .sms = 0, .has_voice = 1, .voice = 2 };
        size_t body_size = jdp_encode_service_status_body(&status, body,
                                                           sizeof(body));
        assert(body_size == sizeof(expected));
        assert(!memcmp(body, expected, sizeof(expected)));
        status.has_sms = status.has_voice = 0;
        body_size = jdp_encode_service_status_body(&status, body, sizeof(body));
        assert(body_size == sizeof(expected));
        assert(body[7] == 4 && body[25] == 4);
        status.has_sms = 1; status.sms = 3;
        assert(jdp_encode_service_status_body(&status, body, sizeof(body)) == 0);
        assert(jdp_encode_service_status_body(&status, body, 1) == 0);
    }
    puts("jason donor IMS protocol tests passed");
    return 0;
}
