#define _GNU_SOURCE
#include "ims.h"
#include "ims_donor_protocol.h"
#include "imss.h"
#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

int jason_ims_donor_start(void);
static int status_available = 1;
static unsigned ims_registration = JI_REG_REGISTERED;
static unsigned ims_set_calls, ims_enabled = 1, ims_set_fail, ims_set_fail_call;
static unsigned ims_set_history[16];
static unsigned ims_sms_known = 1, ims_sms_status = 0;
static unsigned ims_voice_known = 1, ims_voice_status = 2;

int ji_read(struct ji_status *out)
{
    memset(out, 0, sizeof(*out));
    out->registration = ims_registration;
    out->has_sms = ims_sms_known; out->sms = ims_sms_status;
    out->has_voice = ims_voice_known; out->voice = ims_voice_status;
    return status_available ? 0 : -1;
}

int jis_read(struct jis_status *out, struct jis_error *error)
{
    (void)error;
    memset(out, 0, sizeof(*out));
    out->ims.known = out->volte.known = out->mobile_data.known = 1;
    out->wifi_calling.known = out->sms.known = 1;
    out->ims.value = ims_enabled;
    out->volte.value = 1;
    out->mobile_data.value = 1;
    out->wifi_calling.value = 0;
    out->sms.value = 1;
    return 0;
}

int jis_set_ims_enabled(unsigned enabled, struct jis_error *error)
{
    (void)error;
    ++ims_set_calls;
    if (ims_set_calls <= sizeof(ims_set_history) / sizeof(ims_set_history[0]))
        ims_set_history[ims_set_calls - 1] = enabled;
    if (enabled > 1 || ims_set_fail || ims_set_calls == ims_set_fail_call) return -1;
    ims_enabled = enabled;
    return 0;
}

static void transfer(int fd, unsigned char *data, size_t size, int write_data)
{
    while (size) {
        ssize_t n = write_data ? write(fd, data, size) : read(fd, data, size);
        assert(n > 0);
        data += n;
        size -= (size_t)n;
    }
}

static size_t receive_frame(int fd, unsigned char *frame, size_t capacity,
                            struct jdp_request *decoded)
{
    unsigned char header[4];
    size_t payload_size;
    transfer(fd, header, sizeof(header), 0);
    payload_size = ((size_t)header[0] << 24) | ((size_t)header[1] << 16) |
                   ((size_t)header[2] << 8) | header[3];
    assert(payload_size <= capacity - sizeof(header));
    memcpy(frame, header, sizeof(header));
    transfer(fd, frame + sizeof(header), payload_size, 0);
    assert(jdp_decode_frame(frame, payload_size + sizeof(header), decoded) == 0);
    return payload_size + sizeof(header);
}

static void consume_bootstrap(int fd)
{
    struct jdp_request event;
    unsigned char frame[256];
    size_t size;
    if (status_available) {
        size = receive_frame(fd, frame, sizeof(frame), &event);
        assert(event.type == 3 && event.id == 210 && event.error == 0);
        assert(size > (size_t)5 + frame[4]); /* real SrvStatusList snapshot */
    }
    size = receive_frame(fd, frame, sizeof(frame), &event);
    assert(event.type == 3 && event.id == 204 && event.error == 0);
    assert(size == (size_t)5 + frame[4]); /* empty network-change event */
}

static int connect_endpoint(const char *path)
{
    struct sockaddr_un address;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    unsigned attempt;
    assert(fd >= 0);
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    strcpy(address.sun_path, path);
    for (attempt = 0; attempt < 100; ++attempt) {
        if (!connect(fd, (struct sockaddr *)&address, sizeof(address))) break;
        assert(errno == ECONNREFUSED || errno == EINTR);
        usleep(10000);
    }
    assert(attempt < 100);
    consume_bootstrap(fd);
    return fd;
}

static size_t transact_body(const char *path, unsigned id,
                            const unsigned char *body, size_t body_size,
                            unsigned char *reply, size_t capacity)
{
    unsigned char request[64], header[4];
    struct jdp_request decoded;
    size_t request_size, payload_size;
    int fd = connect_endpoint(path);
    request_size = jdp_encode_frame(request, sizeof(request), 0x12345678,
                                    1, id, 0, body, body_size);
    assert(request_size > 0);
    transfer(fd, request, request_size, 1);
    transfer(fd, header, sizeof(header), 0);
    payload_size = ((size_t)header[0] << 24) | ((size_t)header[1] << 16) |
                   ((size_t)header[2] << 8) | header[3];
    if (payload_size > capacity - sizeof(header))
        fprintf(stderr, "unexpected endpoint payload size=%lu for request=%u\n",
                (unsigned long)payload_size, id);
    assert(payload_size <= capacity - sizeof(header));
    memcpy(reply, header, sizeof(header));
    transfer(fd, reply + sizeof(header), payload_size, 0);
    assert(jdp_decode_frame(reply, payload_size + sizeof(header), &decoded) == 0);
    assert(decoded.type == 2 && decoded.id == id && decoded.token == 0x12345678);
    if (id == 26 && decoded.error != 0) {
        struct pollfd pending = { fd, POLLIN, 0 };
        assert(poll(&pending, 1, 20) == 0); /* Failed control sends no refresh. */
    }
    close(fd);
    return payload_size + sizeof(header);
}

static size_t transact(const char *path, unsigned id, unsigned char *reply,
                       size_t capacity)
{
    return transact_body(path, id, NULL, 0, reply, capacity);
}

int main(void)
{
    struct sockaddr_un address;
    struct jdp_request response;
    unsigned char reply[128];
    char path[sizeof(address.sun_path)], fd_text[16];
    size_t size, body_offset;
    int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(listener >= 0);
    snprintf(path, sizeof(path), "/tmp/jason-ims-donor-%ld", (long)getpid());
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    strcpy(address.sun_path, path);
    unlink(path);
    assert(bind(listener, (struct sockaddr *)&address, sizeof(address)) == 0);
    snprintf(fd_text, sizeof(fd_text), "%d", listener);
    assert(setenv("ANDROID_SOCKET_qmux_radio/rild_ims", fd_text, 1) == 0);
    assert(jason_ims_donor_start() == 0);

    /* The endpoint can win the boot race with IMSA. It must refresh an
     * already-connected donor after the modem query becomes available. */
    status_available = 0;
    {
        struct pollfd pending = { -1, 0, 0 };
        int fd = connect_endpoint(path);
        status_available = 1;
        pending.fd = fd; pending.events = POLLIN; pending.revents = 0;
        assert(poll(&pending, 1, 2000) == 1);
        consume_bootstrap(fd);
        close(fd);
    }

    size = transact(path, 1, reply, sizeof(reply));
    assert(jdp_decode_frame(reply, size, &response) == 0 && response.error == 0);
    body_offset = 5 + reply[4];
    assert(size == body_offset + 2 && reply[body_offset] == 0x08 &&
           reply[body_offset + 1] == 1);

    size = transact(path, 29, reply, sizeof(reply));
    assert(jdp_decode_frame(reply, size, &response) == 0 && response.error == 0);
    body_offset = 5 + reply[4];
    assert(size == body_offset + 36 && reply[body_offset] == 0x12 &&
           reply[body_offset + 5] == 1 && reply[body_offset + 23] == 6);
    ims_sms_known = ims_voice_known = 0;
    size = transact(path, 29, reply, sizeof(reply));
    body_offset = 5 + reply[4];
    assert(jdp_decode_frame(reply, size, &response) == 0 && response.error == 0);
    assert(reply[body_offset + 7] == 4 && reply[body_offset + 25] == 4);
    ims_sms_known = ims_voice_known = 1;

    size = transact(path, 6, reply, sizeof(reply));
    assert(jdp_decode_frame(reply, size, &response) == 0 && response.error == 0);
    assert(size == (size_t)5 + reply[4]); /* Empty CallList means no active calls. */

    ims_registration = JI_REG_NOT_REGISTERED;
    ims_enabled = 0;
    size = transact_body(path, 26, (const unsigned char[]){0x08,0x01}, 2,
                         reply, sizeof(reply));
    assert(jdp_decode_frame(reply, size, &response) == 0 && response.error == 0);
    assert(ims_set_calls == 1 && ims_enabled == 1);
    assert(ims_registration == JI_REG_NOT_REGISTERED); /* Setting is not registration. */

    size = transact_body(path, 26, (const unsigned char[]){0x08,0x02}, 2,
                         reply, sizeof(reply));
    assert(jdp_decode_frame(reply, size, &response) == 0 && response.error == 0);
    assert(ims_set_calls == 2 && ims_enabled == 0);
    assert(ims_registration == JI_REG_NOT_REGISTERED);

    /* If IMS was already enabled, request26 must generate one off/on edge. */
    ims_enabled = 1;
    size = transact_body(path, 26, (const unsigned char[]){0x08,0x01}, 2,
                         reply, sizeof(reply));
    assert(jdp_decode_frame(reply, size, &response) == 0 && response.error == 0);
    assert(ims_set_calls == 4 && ims_enabled == 1);
    assert(ims_set_history[2] == 0 && ims_set_history[3] == 1);
    assert(ims_registration == JI_REG_NOT_REGISTERED);

    /* A failed enable after a confirmed disable is restored once. */
    ims_set_fail_call = ims_set_calls + 2;
    size = transact_body(path, 26, (const unsigned char[]){0x08,0x01}, 2,
                         reply, sizeof(reply));
    assert(jdp_decode_frame(reply, size, &response) == 0 && response.error == 2);
    assert(ims_set_calls == 7 && ims_enabled == 1);
    assert(ims_set_history[4] == 0 && ims_set_history[5] == 1 &&
           ims_set_history[6] == 1);
    ims_set_fail_call = 0;

    size = transact_body(path, 26, (const unsigned char[]){0x08,0x03}, 2,
                         reply, sizeof(reply));
    assert(jdp_decode_frame(reply, size, &response) == 0 && response.error == 2);
    assert(ims_set_calls == 7); /* Invalid state must not write IMSS. */

    ims_set_fail = 1;
    size = transact_body(path, 26, (const unsigned char[]){0x08,0x01}, 2,
                         reply, sizeof(reply));
    assert(jdp_decode_frame(reply, size, &response) == 0 && response.error == 2);
    assert(ims_set_calls == 8 && ims_enabled == 1);
    ims_set_fail = 0;

    status_available = 0;
    size = transact(path, 1, reply, sizeof(reply));
    assert(jdp_decode_frame(reply, size, &response) == 0 && response.error == 2);

    size = transact(path, 29, reply, sizeof(reply));
    assert(jdp_decode_frame(reply, size, &response) == 0 && response.error == 2);
    close(listener);
    unlink(path);
    puts("jason donor IMS endpoint tests passed");
    return 0;
}
