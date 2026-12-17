#include "ims.h"
#include "ims_donor_protocol.h"
#include "imss.h"
#include <cutils/sockets.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#ifdef ANDROID
#include <android/log.h>
#define IMSD_LOG(...) __android_log_print(ANDROID_LOG_INFO, "jason-ims-donor", __VA_ARGS__)
#else
#define IMSD_LOG(...) do { } while (0)
#endif

#define IMSD_MAX_FRAME 4096
#ifndef IMSD_STATUS_POLL_MS
#define IMSD_STATUS_POLL_MS 5000
#endif
#define IMSD_REQUEST_REGISTRATION_STATE 1
#define IMSD_REQUEST_GET_CURRENT_CALLS 6
#define IMSD_REQUEST_REGISTRATION_STATE_CHANGE 26
#define IMSD_REQUEST_QUERY_SERVICE_STATUS 29
#define IMSD_RESPONSE_SOLICITED 2
#define IMSD_RESPONSE_UNSOLICITED 3
#define IMSD_UNSOL_SERVICE_STATUS_UPDATE 210
#define IMSD_UNSOL_IMS_NETWORK_STATE_CHANGED 204
#define IMSD_ERROR_GENERIC_FAILURE 2
#define IMSD_ERROR_REQUEST_NOT_SUPPORTED 6

static int read_all(int fd, unsigned char *p, size_t n)
{
    while (n) {
        ssize_t got = read(fd, p, n);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return -1;
        p += got; n -= (size_t)got;
    }
    return 0;
}

static int write_all(int fd, const unsigned char *p, size_t n)
{
    while (n) {
        ssize_t sent = write(fd, p, n);
        if (sent < 0 && errno == EINTR) continue;
        if (sent <= 0) return -1;
        p += sent; n -= (size_t)sent;
    }
    return 0;
}

static int publish_state_events(int fd, const char *cause,
                                const struct ji_status *status);
static int send_state_events(int fd, const char *cause,
                             struct ji_status *last_status, int *had_status);

static int enable_ims_for_registration(struct jis_error *error)
{
    struct jis_status status;
    struct jis_error read_error, restore_error;
    if (jis_read(&status, &read_error) || !status.ims.known) {
        *error = read_error;
        return -1;
    }
    if (!status.ims.value) return jis_set_ims_enabled(1, error);

    /* A plain IMS-enable=1 rewrite is a no-op when the modem already has
     * IMS enabled. Generate one guarded off/on edge to request registration. */
    IMSD_LOG("registration retry edge: IMS-enable already 1; setting 0 then 1");
    if (jis_set_ims_enabled(0, error) || jis_set_ims_enabled(1, error)) {
        /* SET transport errors can be uncertain. Restore only if a fresh
         * read confirms IMS is still off; never blindly resend an uncertain SET. */
        if (!jis_read(&status, &read_error) && status.ims.known &&
            !status.ims.value && jis_set_ims_enabled(1, &restore_error)) {
            IMSD_LOG("registration edge restore failed: IMSS message=0x%04x result=%u code=%u",
                     restore_error.message, restore_error.result, restore_error.code);
        }
        return -1;
    }
    return 0;
}

static int handle_frame(int fd, const unsigned char *frame, size_t size)
{
    struct jdp_request request;
    struct ji_status status;
    struct jis_status imss_status;
    struct jis_error imss_error, imss_status_error;
    unsigned char body[128], response[IMSD_MAX_FRAME + 4];
    const unsigned char *body_ptr = NULL, *request_body;
    size_t body_size = 0, response_size;
    size_t request_body_size;
    unsigned reported_state;
    unsigned error = 0;
    if (jdp_decode_frame(frame, size, &request) || request.type != 1) return -1;
    /* Registration and call polling are frequent; keep them quiet. */
    if (request.id != IMSD_REQUEST_REGISTRATION_STATE &&
        request.id != IMSD_REQUEST_GET_CURRENT_CALLS)
        IMSD_LOG("donor request received id=%u", request.id);
    request_body = frame + 5 + frame[4];
    request_body_size = size - (size_t)(request_body - frame);
    if (request.id == IMSD_REQUEST_REGISTRATION_STATE) {
        if (ji_read(&status)) error = IMSD_ERROR_GENERIC_FAILURE;
        else {
            /* Donor enum: REGISTERED=1, NOT_REGISTERED=2. */
            body[0] = 0x08; /* Registration.state, protobuf int32 field1 */
            body[1] = (unsigned char)jdp_registration_state(status.registration);
            body_ptr = body; body_size = 2;
        }
    } else if (request.id == IMSD_REQUEST_QUERY_SERVICE_STATUS) {
        if (ji_read(&status)) error = IMSD_ERROR_GENERIC_FAILURE;
        else {
            body_size = jdp_encode_service_status_body(&status, body,
                                                        sizeof(body));
            if (!body_size) error = IMSD_ERROR_GENERIC_FAILURE;
            else body_ptr = body;
        }
    } else if (request.id == IMSD_REQUEST_GET_CURRENT_CALLS) {
        /* An empty CallList protobuf has no fields.  Returning success with
         * an empty body tells ImsCallTracker that there are no IMS calls;
         * REQUEST_NOT_SUPPORTED makes it immediately poll again. */
    } else if (request.id == IMSD_REQUEST_REGISTRATION_STATE_CHANGE) {
        /* QCRIL maps REGISTERED to IMSS IMS-enable=1 and NOT_REGISTERED
         * to IMS-enable=0. The live IMSA state is the result of this control,
         * so requiring it to match first would prevent registration from
         * starting. jis_set_ims_enabled preserves other flags and reads back. */
        if (jdp_decode_registration_body(request_body, request_body_size,
                                         &reported_state)) {
            IMSD_LOG("registration control rejected: malformed state");
            error = IMSD_ERROR_GENERIC_FAILURE;
        } else if ((reported_state == 1 ?
                    enable_ims_for_registration(&imss_error) :
                    jis_set_ims_enabled(0, &imss_error))) {
            IMSD_LOG("registration control failed: IMSS message=0x%04x result=%u code=%u",
                     imss_error.message, imss_error.result, imss_error.code);
            error = IMSD_ERROR_GENERIC_FAILURE;
        } else {
            IMSD_LOG("registration control applied IMS-enable=%u; awaiting live IMSA",
                     reported_state == 1 ? 1u : 0u);
            if (!jis_read(&imss_status, &imss_status_error)) {
                IMSD_LOG("IMSS flags IMS=%u VoLTE=%u mobile-data=%u WFC=%u SMS=%u",
                         imss_status.ims.value, imss_status.volte.value,
                         imss_status.mobile_data.value,
                         imss_status.wifi_calling.value, imss_status.sms.value);
            } else {
                IMSD_LOG("IMSS flag snapshot unavailable message=0x%04x result=%u code=%u",
                         imss_status_error.message, imss_status_error.result,
                         imss_status_error.code);
            }
        }
    } else error = IMSD_ERROR_REQUEST_NOT_SUPPORTED;
    response_size = jdp_encode_frame(response, sizeof(response), request.token,
                                     IMSD_RESPONSE_SOLICITED, request.id,
                                     error, body_ptr, body_size);
    if (!response_size || write_all(fd, response, response_size)) return -1;
    return 0;
}

/*
 * ImsPhone queries registration and service status as soon as it is created,
 * before the delayed RIL listener is necessarily accepting clients. The donor
 * receiver does not replay those failed startup queries after connecting. On
 * each new client, publish the real service snapshot when available and signal
 * registration-state refresh; the follow-up request still reads IMSA live.
 */
static int publish_state_events(int fd, const char *cause,
                                const struct ji_status *status)
{
    unsigned char body[128], frame[IMSD_MAX_FRAME + 4];
    size_t body_size = 0, frame_size;
    (void)cause; /* The non-Android test build compiles logging away. */
    if (status) {
        body_size = jdp_encode_service_status_body(status, body,
                                                   sizeof(body));
        if (!body_size) {
            IMSD_LOG("donor bootstrap service-status encoding failed");
            return -1;
        }
        frame_size = jdp_encode_frame(frame, sizeof(frame), 0,
                                      IMSD_RESPONSE_UNSOLICITED,
                                      IMSD_UNSOL_SERVICE_STATUS_UPDATE, 0,
                                      body, body_size);
        if (!frame_size || write_all(fd, frame, frame_size)) return -1;
        IMSD_LOG("donor %s published IMS service snapshot", cause);
    }

    /* This event makes the audited donor ImsPhone re-query registration. */
    frame_size = jdp_encode_frame(frame, sizeof(frame), 0,
                                  IMSD_RESPONSE_UNSOLICITED,
                                  IMSD_UNSOL_IMS_NETWORK_STATE_CHANGED, 0,
                                  NULL, 0);
    if (!frame_size || write_all(fd, frame, frame_size)) return -1;
    IMSD_LOG("donor %s requested IMS registration refresh%s",
             cause, status ? "" : " (IMSA snapshot unavailable)");
    return 0;
}

static int send_state_events(int fd, const char *cause,
                             struct ji_status *last_status, int *had_status)
{
    struct ji_status status;
    int available = ji_read(&status) == 0;
    if (last_status && had_status) {
        *had_status = available;
        if (available) *last_status = status;
    }
    return publish_state_events(fd, cause, available ? &status : NULL);
}

static void serve_client(int fd)
{
    struct ji_status last_status;
    int have_status = 0;
    if (send_state_events(fd, "connect bootstrap", &last_status,
                          &have_status)) return;
    for (;;) {
        unsigned char header[4], frame[IMSD_MAX_FRAME + 4];
        size_t n;
        struct pollfd client = { fd, POLLIN, 0 };
        int ready = poll(&client, 1, IMSD_STATUS_POLL_MS);
        if (ready < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (!ready) {
            struct ji_status current;
            int available = ji_read(&current) == 0;
            if (available && (!have_status ||
                memcmp(&last_status, &current, sizeof(current)))) {
                if (publish_state_events(fd, "IMSA state change", &current)) return;
                last_status = current;
                have_status = 1;
            } else if (!available) have_status = 0;
            continue;
        }
        if (client.revents & (POLLERR | POLLHUP | POLLNVAL)) return;
        if (read_all(fd, header, sizeof(header))) return;
        n = ((size_t)header[0] << 24) | ((size_t)header[1] << 16) |
            ((size_t)header[2] << 8) | header[3];
        if (!n || n > IMSD_MAX_FRAME) return;
        memcpy(frame, header, sizeof(header));
        if (read_all(fd, frame + sizeof(header), n) ||
            handle_frame(fd, frame, n + sizeof(header))) return;
    }
}

static void *ims_donor_thread(void *unused)
{
    int server = android_get_control_socket("qmux_radio/rild_ims");
    (void)unused;
    if (server < 0) { IMSD_LOG("init socket unavailable errno=%d", errno); return NULL; }
    if (listen(server, 2)) {
        IMSD_LOG("init socket listen failed errno=%d", errno);
        return NULL;
    }
    IMSD_LOG("donor IMS query endpoint ready");
    for (;;) {
        int client = accept(server, NULL, NULL);
        if (client < 0) { if (errno == EINTR) continue; break; }
        IMSD_LOG("donor client connected");
        serve_client(client);
        IMSD_LOG("donor client disconnected");
        close(client);
    }
    return NULL;
}

int jason_ims_donor_start(void)
{
    pthread_t thread;
    int rc = pthread_create(&thread, NULL, ims_donor_thread, NULL);
    if (rc) return -1;
    pthread_detach(thread);
    return 0;
}
