/* QMUXD socket adapter: legacy MIUI QMI clients -> MSM IPC Router services. */
#include "qmi.h"
#include <cutils/sockets.h>
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <android/log.h>
#include <cutils/properties.h>

#define JQMD_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "jason-qmuxd", __VA_ARGS__)
#define JQMD_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "jason-qmuxd", __VA_ARGS__)
#define QMUXD_SOCKET "qmux_radio/qmux_connect_socket"
#define QMUXD_WRITE_QMI_SDU 0u
#define QMUXD_IF_ALLOC_CLIENT 1u
#define QMUXD_IF_RELEASE_CLIENT 2u
#define QMUXD_IF_POWER_UP_INIT 4u
#define QMUXD_IF_POWER_DOWN_RELEASE 5u
#define QMUXD_IF_GET_VERSION_LIST 10u
#define QMUXD_RAW_QMI_CTL 11u
#define QMUXD_IF_PAYLOAD_SIZE 856u
#define QMUXD_IF_SERVICE_ERROR (-2)
#define QMUXD_HEADER_SIZE 40u
#define QMUXD_MAX_FRAME (QMUXD_HEADER_SIZE + sizeof(((struct jq_reply *)0)->bytes))
#define QMUXD_INPUT_SIZE (2u + QMUXD_MAX_FRAME)
#define QMUXD_MAX_CLIENTS 24u
#define QMI_CTL_GET_VERSION_INFO 0x0021u
#define QMI_CTL_GET_CLIENT_ID 0x0022u
#define QMI_CTL_RELEASE_CLIENT_ID 0x0023u
#define QMI_CTL_SET_INSTANCE_ID 0x0020u
#define QMI_CTL_SYNC 0x0027u
#define QMI_CTL_ERROR_GENERIC 0x0003u

struct qmuxd_header {
    uint16_t length;
    uint8_t unused0[2];
    uint32_t client_id;
    uint32_t message;
    uint32_t client_id_again;
    uint32_t transaction;
    int32_t system_error;
    uint32_t qmi_error;
    uint32_t channel;
    uint8_t service;
    uint8_t unused2[3];
    uint8_t qmi_client;
    uint8_t flags;
    uint8_t unused3[2];
} __attribute__((packed));
typedef char qmuxd_header_must_be_40_bytes[sizeof(struct qmuxd_header) == QMUXD_HEADER_SIZE ? 1 : -1];

struct qmi_client {
    unsigned used;
    unsigned service;
    unsigned client;
    uint32_t channel;
    struct jq_link link;
};

struct connection {
    int fd;
    uint32_t id;
    unsigned char input[QMUXD_INPUT_SIZE];
    size_t input_size;
    struct qmi_client clients[QMUXD_MAX_CLIENTS];
};

/* Bootstrap QMI IDL major/minor advertisement; verify the MPSS values on-device. */
static const unsigned supported_services[] = {
    0x01, 0x02, 0x03, 0x05, 0x09, 0x0b, 0x12, 0x1a, 0x21, 0x24, 0x2b, 0x2f
};

#define QMUXD_MAX_VERSIONS (1 + sizeof(supported_services) / sizeof(supported_services[0]))

struct service_version {
    uint8_t service;
    uint16_t major;
    uint16_t minor;
};

static int property_is(const char *name, const char *expected)
{
    char value[PROPERTY_VALUE_MAX];
    property_get(name, value, "");
    return !strcmp(value, expected);
}

static uint16_t get_le16(const unsigned char *p)
{ return (uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8); }

static void put_le16(unsigned char *p, unsigned value)
{ p[0] = (unsigned char)value; p[1] = (unsigned char)(value >> 8); }

static uint32_t get_le32(const unsigned char *p)
{ return (uint32_t)get_le16(p) | (uint32_t)get_le16(p + 2) << 16; }

static void put_le32(unsigned char *p, uint32_t value)
{ put_le16(p, value); put_le16(p + 2, value >> 16); }

static int write_all(int fd, const void *data, size_t size)
{
    const unsigned char *p = data;
    while (size) {
        ssize_t n = send(fd, p, size, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += n; size -= (size_t)n;
    }
    return 0;
}

static struct qmi_client *find_client(struct connection *c, unsigned service, unsigned client)
{
    for (unsigned i = 0; i < QMUXD_MAX_CLIENTS; ++i)
        if (c->clients[i].used && c->clients[i].service == service &&
            c->clients[i].client == client) return &c->clients[i];
    return NULL;
}

static struct qmi_client *allocate_client(struct connection *c, unsigned service,
                                          uint32_t channel)
{
    unsigned client;
    struct qmi_client *slot = NULL;
    for (unsigned i = 0; i < QMUXD_MAX_CLIENTS; ++i)
        if (!c->clients[i].used) { slot = &c->clients[i]; break; }
    if (!slot) return NULL;
    for (client = 1; client < 256; ++client)
        if (!find_client(c, service, client)) break;
    if (client == 256) return NULL;
    memset(slot, 0, sizeof(*slot)); slot->link.fd = -1;
    if (jq_link_open(service, &slot->link)) return NULL;
    slot->service = service; slot->client = client; slot->channel = channel; slot->used = 1;
    JQMD_LOGI("allocated QMI service=0x%02x client=%u ipc_port=0x%x",
              service, client, slot->link.port);
    return slot;
}

static void release_client(struct qmi_client *client)
{
    if (!client || !client->used) return;
    JQMD_LOGI("released QMI service=0x%02x client=%u", client->service, client->client);
    jq_link_close(&client->link); memset(client, 0, sizeof(*client));
    client->link.fd = -1;
}

static void close_clients(struct connection *c)
{
    for (unsigned i = 0; i < QMUXD_MAX_CLIENTS; ++i) release_client(&c->clients[i]);
}

static const unsigned char *find_tlv(const unsigned char *p, size_t size,
                                     unsigned type, size_t *value_size)
{
    size_t offset = 6;
    *value_size = 0;
    while (offset < size) {
        unsigned length;
        if (size - offset < 3) return NULL;
        length = get_le16(p + offset + 1); offset += 3;
        if (length > size - offset) return NULL;
        if (p[offset - 3] == type) {
            *value_size = length;
            return p + offset;
        }
        offset += length;
    }
    return NULL;
}

static int append_tlv(unsigned char *p, size_t capacity, size_t *used,
                      unsigned type, const unsigned char *value, size_t length)
{
    if (length > 65535 || *used > capacity || capacity - *used < length + 3) return -1;
    p[(*used)++] = (unsigned char)type;
    put_le16(p + *used, (unsigned)length); *used += 2;
    if (length) memcpy(p + *used, value, length);
    *used += length;
    return 0;
}

static int send_qmuxd_packet(struct connection *c, const struct qmuxd_header *request,
                             unsigned message, unsigned service, unsigned client,
                             const unsigned char *payload,
                             size_t payload_size, int system_error, unsigned qmi_error)
{
    unsigned char packet[QMUXD_MAX_FRAME];
    struct qmuxd_header header;
    size_t length = sizeof(header) + payload_size;
    if (length > sizeof(packet)) return -1;
    memset(&header, 0, sizeof(header));
    header.length = (uint16_t)length;
    header.client_id = c->id; header.message = message;
    header.client_id_again = c->id; header.transaction = request->transaction;
    header.system_error = system_error; header.qmi_error = qmi_error;
    header.channel = request->channel;
    header.service = (uint8_t)service; header.qmi_client = (uint8_t)client;
    memcpy(packet, &header, sizeof(header));
    if (payload_size) memcpy(packet + sizeof(header), payload, payload_size);
    return write_all(c->fd, packet, length);
}

static int send_control_response(struct connection *c, const struct qmuxd_header *request,
                                 const unsigned char *qmi, size_t qmi_size,
                                 unsigned result, unsigned error,
                                 const unsigned char *extra_tlvs, size_t extra_size)
{
    unsigned char response[256];
    unsigned char result_tlv[4] = {0};
    size_t used = 6;
    if (qmi_size < 6 || qmi_size > sizeof(response)) return -1;
    response[0] = 1;
    response[1] = qmi[1];
    memcpy(response + 2, qmi + 2, 2);
    put_le16(result_tlv, result); put_le16(result_tlv + 2, error);
    if (append_tlv(response, sizeof(response), &used, 2, result_tlv, sizeof(result_tlv))) return -1;
    if (extra_size > sizeof(response) - used) return -1;
    if (extra_size) memcpy(response + used, extra_tlvs, extra_size);
    used += extra_size;
    put_le16(response + 4, (unsigned)(used - 6));
    return send_qmuxd_packet(c, request, QMUXD_WRITE_QMI_SDU, 0, 0, response, used, 0, error);
}

static unsigned service_versions(struct service_version *versions)
{
    unsigned count = 1;
    versions[0] = (struct service_version){0, 1, 0};
    for (unsigned i = 0; i < sizeof(supported_services) / sizeof(supported_services[0]); ++i) {
        struct jq_link probe = {.fd = -1};
        unsigned service = supported_services[i];
        if (jq_link_open(service, &probe)) continue;
        jq_link_close(&probe);
        versions[count++] = (struct service_version){service, service == 0x09 ? 2 : 1, 0};
    }
    return count;
}

static int handle_if_request(struct connection *c, const struct qmuxd_header *request,
                             const unsigned char *payload, size_t size)
{
    unsigned char response[QMUXD_IF_PAYLOAD_SIZE] = {0};
    struct qmi_client *slot;
    unsigned service;
    int system_error = 0;
    unsigned qmi_error = 0;

    if (size != sizeof(response)) return -1;
    switch (request->message) {
    case QMUXD_IF_POWER_UP_INIT:
        JQMD_LOGI("QMUX IF power-up init transaction=%u payload=%u",
                  request->transaction, (unsigned)size);
        break;
    case QMUXD_IF_GET_VERSION_LIST: {
        struct service_version versions[QMUXD_MAX_VERSIONS];
        unsigned count = service_versions(versions);
        /* The IF ABI uses a 32-bit count and aligned 6-byte rows. CTL has
         * a different layout with a one-byte count and packed rows. */
        put_le32(response, count);
        for (unsigned i = 0; i < count; ++i) {
            unsigned char *row = response + 4 + i * 6;
            row[0] = versions[i].service;
            put_le16(row + 2, versions[i].major);
            put_le16(row + 4, versions[i].minor);
        }
        JQMD_LOGI("QMUX IF version list channel=%u services=%u", request->channel, count);
        break;
    }
    case QMUXD_IF_ALLOC_CLIENT:
        service = get_le32(payload);
        if (!service || service > 255) return -1;
        slot = allocate_client(c, service, request->channel);
        if (slot) response[0] = (unsigned char)slot->client;
        else {
            system_error = QMUXD_IF_SERVICE_ERROR;
            qmi_error = QMI_CTL_ERROR_GENERIC;
        }
        break;
    case QMUXD_IF_RELEASE_CLIENT:
        service = get_le32(payload);
        if (!service || service > 255 || !payload[4]) return -1;
        slot = find_client(c, service, payload[4]);
        if (slot && slot->channel == request->channel) release_client(slot);
        break;
    case QMUXD_IF_POWER_DOWN_RELEASE:
        close_clients(c);
        break;
    default:
        return -1;
    }
    /* Type 0 is routed to the donor's QMI data callback. The IF waiter
     * matches the transaction in a same-type reply with a full command union. */
    return send_qmuxd_packet(c, request, request->message, 0, 0, response, sizeof(response),
                             system_error, qmi_error);
}

static int valid_control_tlvs(const unsigned char *qmi, size_t size)
{
    unsigned char seen[256] = {0};
    size_t offset = 6;
    while (offset < size) {
        unsigned type, length;
        if (size - offset < 3) return 0;
        type = qmi[offset]; length = get_le16(qmi + offset + 1); offset += 3;
        if (seen[type]++ || length > size - offset) return 0;
        offset += length;
    }
    return offset == size;
}

static int handle_control(struct connection *c, const struct qmuxd_header *request,
                          const unsigned char *qmi, size_t size)
{
    unsigned message;
    size_t tlv_size;
    const unsigned char *value;
    unsigned char extra[128];
    size_t extra_size = 0;
    struct qmi_client *slot;
    if (size < 6 || qmi[0] != 0 || get_le16(qmi + 4) != size - 6 ||
        !valid_control_tlvs(qmi, size)) return -1;
    message = get_le16(qmi + 2);
    switch (message) {
    case QMI_CTL_GET_CLIENT_ID:
        value = find_tlv(qmi, size, 1, &tlv_size);
        if (!value || tlv_size != 1 || !value[0])
            return send_control_response(c, request, qmi, size, 1, QMI_CTL_ERROR_GENERIC, NULL, 0);
        slot = allocate_client(c, value[0], request->channel);
        if (!slot)
            return send_control_response(c, request, qmi, size, 1, 3, NULL, 0);
        {
            unsigned char client_id[2] = {(unsigned char)slot->service, (unsigned char)slot->client};
            if (append_tlv(extra, sizeof(extra), &extra_size, 1, client_id, sizeof(client_id))) return -1;
        }
        return send_control_response(c, request, qmi, size, 0, 0, extra, extra_size);
    case QMI_CTL_RELEASE_CLIENT_ID:
        value = find_tlv(qmi, size, 1, &tlv_size);
        if (!value || tlv_size != 2)
            return send_control_response(c, request, qmi, size, 1, QMI_CTL_ERROR_GENERIC, NULL, 0);
        slot = find_client(c, value[0], value[1]);
        if (slot && slot->channel == request->channel) release_client(slot);
        if (append_tlv(extra, sizeof(extra), &extra_size, 1, value, 2)) return -1;
        return send_control_response(c, request, qmi, size, 0, 0, extra, extra_size);
    case QMI_CTL_GET_VERSION_INFO: {
        struct service_version versions[QMUXD_MAX_VERSIONS];
        unsigned char packed[1 + QMUXD_MAX_VERSIONS * 5];
        unsigned count = service_versions(versions);
        packed[0] = (unsigned char)count;
        for (unsigned i = 0; i < count; ++i) {
            unsigned char *row = packed + 1 + i * 5;
            row[0] = versions[i].service;
            put_le16(row + 1, versions[i].major);
            put_le16(row + 3, versions[i].minor);
        }
        if (append_tlv(extra, sizeof(extra), &extra_size, 1, packed, 1 + count * 5)) return -1;
        return send_control_response(c, request, qmi, size, 0, 0, extra, extra_size);
    }
    case QMI_CTL_SET_INSTANCE_ID:
        value = find_tlv(qmi, size, 1, &tlv_size);
        if (!value || tlv_size != 1)
            return send_control_response(c, request, qmi, size, 1, QMI_CTL_ERROR_GENERIC, NULL, 0);
        {
            unsigned char link_id[2] = {value[0], 0};
            if (append_tlv(extra, sizeof(extra), &extra_size, 1, link_id, sizeof(link_id))) return -1;
        }
        return send_control_response(c, request, qmi, size, 0, 0, extra, extra_size);
    case 0x0026u:
        value = find_tlv(qmi, size, 0x10, &tlv_size);
        if (!value || tlv_size != 2)
            return send_control_response(c, request, qmi, size, 1, QMI_CTL_ERROR_GENERIC, NULL, 0);
        {
            size_t format_size = 0;
            const unsigned char *format = find_tlv(qmi, size, 1, &format_size);
            if (format && format_size != 1)
                return send_control_response(c, request, qmi, size, 1, QMI_CTL_ERROR_GENERIC, NULL, 0);
        }
        if (append_tlv(extra, sizeof(extra), &extra_size, 0x10, value, 2)) return -1;
        return send_control_response(c, request, qmi, size, 0, 0, extra, extra_size);
    case QMI_CTL_SYNC:
        return send_control_response(c, request, qmi, size, 0, 0, NULL, 0);
    default:
        return send_control_response(c, request, qmi, size, 1, QMI_CTL_ERROR_GENERIC, NULL, 0);
    }
}

static int handle_request(struct connection *c, const unsigned char *packet, size_t size)
{
    struct qmuxd_header request;
    const unsigned char *qmi;
    size_t qmi_size;
    if (size < sizeof(request)) return -1;
    memcpy(&request, packet, sizeof(request));
    if (request.length != size || request.client_id != c->id ||
        request.client_id_again != c->id || request.system_error ||
        (request.service == 0 && request.qmi_client != 0)) return -1;
    qmi = packet + sizeof(request); qmi_size = size - sizeof(request);
    if (request.service == 0) {
        if (request.qmi_client != 0) return -1;
        if (request.message != QMUXD_RAW_QMI_CTL)
            return handle_if_request(c, &request, qmi, qmi_size);
        if (qmi_size < 6 ||
            qmi[1] != (unsigned char)request.transaction)
            return -1;
        return handle_control(c, &request, qmi, qmi_size);
    }
    if (request.message != QMUXD_WRITE_QMI_SDU || qmi_size > sizeof(((struct jq_reply *)0)->bytes) ||
        jq_validate_request(qmi, qmi_size) ||
        (request.transaction && get_le16(qmi + 1) != request.transaction))
        return -1;
    {
        struct qmi_client *client = find_client(c, request.service, request.qmi_client);
        if (!client || client->channel != request.channel)
            return send_qmuxd_packet(c, &request, QMUXD_WRITE_QMI_SDU, request.service,
                                     request.qmi_client, NULL, 0, ENODEV, 0);
        if (client->service == 0x12 || client->service == 0x21 || client->service == 0x2b)
            JQMD_LOGI("QMI TX service=0x%02x client=%u message=0x%04x transaction=%u",
                      client->service, client->client, get_le16(qmi + 3), get_le16(qmi + 1));
        if (jq_link_send_raw(&client->link, qmi, qmi_size)) {
            JQMD_LOGE("QMI TX failed service=0x%02x message=0x%04x errno=%d",
                      client->service, get_le16(qmi + 3), client->link.system_error);
            return send_qmuxd_packet(c, &request, QMUXD_WRITE_QMI_SDU, request.service, request.qmi_client,
                                     NULL, 0, client->link.system_error ? client->link.system_error : EIO, 0);
        }
    }
    return 0;
}

static unsigned response_error(const struct jq_reply *reply)
{
    size_t offset = 7;
    while (offset < reply->size) {
        unsigned length;
        if (reply->size - offset < 3) return 0;
        length = get_le16(reply->bytes + offset + 1);
        if (length > reply->size - offset - 3) return 0;
        if (reply->bytes[offset] == 2 && length == 4)
            return get_le16(reply->bytes + offset + 5);
        offset += 3 + length;
    }
    return 0;
}

static int handle_service_packet(struct connection *c, struct qmi_client *client)
{
    struct jq_reply reply;
    int status;
    status = jq_link_receive_raw(&client->link, &reply);
    if (status) return status < 0 ? -1 : 0;
    if (!reply.size) return 0;
    if (reply.bytes[0] == 4) {
        if (jq_validate_indication(reply.bytes, reply.size)) return 0;
        if (client->service == 0x12 || client->service == 0x21 || client->service == 0x2b)
            JQMD_LOGI("QMI indication service=0x%02x message=0x%04x",
                      client->service, get_le16(reply.bytes + 3));
    } else if (reply.bytes[0] != 2 ||
               jq_validate_reply(reply.bytes, reply.size, get_le16(reply.bytes + 3),
                                 get_le16(reply.bytes + 1))) return 0;
    else if (client->service == 0x12 || client->service == 0x21 || client->service == 0x2b)
        JQMD_LOGI("QMI RX service=0x%02x message=0x%04x transaction=%u error=%u",
                  client->service, get_le16(reply.bytes + 3), get_le16(reply.bytes + 1),
                  response_error(&reply));
    return send_qmuxd_packet(c, &(struct qmuxd_header){.transaction = get_le16(reply.bytes + 1),
                                                      .channel = client->channel},
                             QMUXD_WRITE_QMI_SDU, client->service, client->client,
                             reply.bytes, reply.size, 0,
                             reply.bytes[0] == 2 ? response_error(&reply) : 0);
}

static void reset_connection(struct connection *c)
{
    close_clients(c);
    if (c->fd >= 0) close(c->fd);
    c->fd = -1; c->input_size = 0; c->id = 0;
}

static int process_input(struct connection *c)
{
    while (c->input_size >= 2) {
        unsigned length = get_le16(c->input);
        if (length < QMUXD_HEADER_SIZE || length > QMUXD_MAX_FRAME) return -1;
        if (c->input_size < length) return 0;
        if (handle_request(c, c->input, length)) {
            struct qmuxd_header header;
            memcpy(&header, c->input, sizeof(header));
            JQMD_LOGE("failed QMUX frame type=%u channel=%u service=0x%02x transaction=%u length=%u",
                      header.message, header.channel, header.service, header.transaction, length);
            return -1;
        }
        c->input_size -= length;
        memmove(c->input, c->input + length, c->input_size);
    }
    return 0;
}

static int connection_loop(int listener, int fd)
{
    struct connection c;
    uint32_t id = (uint32_t)getpid();
    memset(&c, 0, sizeof(c)); c.fd = fd;
    c.id = id ? id : 1;
    for (unsigned i = 0; i < QMUXD_MAX_CLIENTS; ++i) c.clients[i].link.fd = -1;
    if (write_all(fd, &c.id, sizeof(c.id))) {
        reset_connection(&c); return -1;
    }
    JQMD_LOGI("accepted QMUX client id=%u", c.id);
    for (;;) {
        struct pollfd pollfds[2 + QMUXD_MAX_CLIENTS];
        struct qmi_client *map[2 + QMUXD_MAX_CLIENTS];
        nfds_t count = 0;
        int status;
        memset(map, 0, sizeof(map));
        pollfds[count].fd = listener; pollfds[count].events = POLLIN; pollfds[count].revents = 0; ++count;
        pollfds[count].fd = c.fd; pollfds[count].events = POLLIN; pollfds[count].revents = 0; ++count;
        for (unsigned i = 0; i < QMUXD_MAX_CLIENTS; ++i) {
            if (!c.clients[i].used || c.clients[i].link.fd < 0) continue;
            pollfds[count].fd = c.clients[i].link.fd; pollfds[count].events = POLLIN;
            pollfds[count].revents = 0; map[count] = &c.clients[i]; ++count;
        }
        status = poll(pollfds, count, -1);
        if (status < 0) { if (errno == EINTR) continue; break; }
        if (pollfds[0].revents & POLLIN) {
            int extra = accept(listener, NULL, NULL);
            if (extra >= 0) close(extra);
        }
        if (pollfds[1].revents & (POLLERR | POLLHUP | POLLNVAL)) break;
        if (pollfds[1].revents & POLLIN) {
            ssize_t n = recv(c.fd, c.input + c.input_size, sizeof(c.input) - c.input_size, 0);
            if (n == 0) break;
            if (n < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) break;
            if (n > 0) {
                c.input_size += (size_t)n;
                if (process_input(&c)) break;
            }
        }
        for (nfds_t i = 2; i < count; ++i) {
            if (!map[i]) continue;
            if (pollfds[i].revents & POLLIN) {
                for (unsigned drained = 0; drained < 32; ++drained) {
                    int rc = handle_service_packet(&c, map[i]);
                    if (rc) break;
                }
            }
            if (pollfds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) release_client(map[i]);
        }
    }
    JQMD_LOGI("QMUX client disconnected id=%u", c.id);
    reset_connection(&c);
    return 0;
}

static int start_qmux_listener(int listener)
{
    if (listen(listener, SOMAXCONN) < 0) {
        JQMD_LOGE("listen on %s failed: %s", QMUXD_SOCKET, strerror(errno));
        return -1;
    }
    return 0;
}

int main(void)
{
    int listener = android_get_control_socket(QMUXD_SOCKET);
    if (listener < 0) {
        JQMD_LOGE("init socket %s unavailable: %s", QMUXD_SOCKET, strerror(errno));
        return 1;
    }
    while (!property_is("sys.jason.ipc.ready", "1") ||
           !property_is("sys.jason.periph.state", "voted") ||
           !property_is("vendor.peripheral.modem.state", "ONLINE")) {
        poll(NULL, 0, 250);
    }
    /* init binds this stream socket but does not call listen(). Publish ready
     * only after the QMUX client endpoint can accept connections. */
    if (start_qmux_listener(listener)) return 1;
    if (property_set("sys.jason.ims.qmuxd.ready", "1")) {
        JQMD_LOGE("could not publish QMUX readiness");
        return 1;
    }
    JQMD_LOGI("IPC Router ready; accepting QMUX clients");
    for (;;) {
        struct pollfd pfd = {listener, POLLIN, 0};
        int status = poll(&pfd, 1, -1);
        if (status < 0 && errno == EINTR) continue;
        if (status < 0 || !(pfd.revents & POLLIN)) {
            JQMD_LOGE("listener poll failed: %s", strerror(errno));
            return 1;
        }
        {
            int fd = accept(listener, NULL, NULL);
            if (fd < 0) { if (errno == EINTR) continue; JQMD_LOGE("accept: %s", strerror(errno)); continue; }
            connection_loop(listener, fd);
        }
    }
    return 0;
}
