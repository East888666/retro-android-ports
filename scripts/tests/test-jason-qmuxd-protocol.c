#include <assert.h>
#include <stdarg.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#define main jason_qmuxd_service_main
#include "../../devices/jason/kitkat/radio/jason_qmuxd.c"
#undef main

int android_get_control_socket(const char *name) { (void)name; return -1; }
int property_get(const char *name, char *value, const char *def)
{
    (void)name;
    strcpy(value, def);
    return 0;
}
int property_set(const char *name, const char *value) { (void)name; (void)value; return 0; }
int __android_log_print(int priority, const char *tag, const char *format, ...)
{
    (void)priority; (void)tag; (void)format;
    return 0;
}
int jq_link_open(unsigned service, struct jq_link *link)
{
    link->fd = (int)service + 100;
    link->service = service;
    link->port = service + 1;
    return 0;
}
void jq_link_close(struct jq_link *link) { link->fd = -1; }
static unsigned last_tx_service;
static uint16_t last_tx_transaction;
int jq_link_send_raw(struct jq_link *link, const unsigned char *frame, size_t size)
{
    assert(size >= 7);
    last_tx_service = link->service;
    last_tx_transaction = get_le16(frame + 1);
    return 0;
}
int jq_link_receive_raw(struct jq_link *link, struct jq_reply *reply)
{ (void)link; (void)reply; return 1; }
int jq_validate_request(const unsigned char *frame, size_t size)
{
    return !frame || size < 7 || frame[0] != 0 || get_le16(frame + 5) != size - 7;
}
int jq_validate_reply(const unsigned char *frame, size_t size,
                      unsigned message, unsigned transaction)
{ (void)frame; (void)size; (void)message; (void)transaction; return 0; }
int jq_validate_indication(const unsigned char *frame, size_t size)
{ (void)frame; (void)size; return 0; }

static void test_listener_activation(void)
{
    struct sockaddr_un address;
    struct pollfd ready;
    char path[sizeof(address.sun_path)];
    int listener, client, accepted;
    int pipe_fds[2];

    snprintf(path, sizeof(path), "/tmp/jason-qmuxd-%ld.sock", (long)getpid());
    unlink(path);
    listener = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(listener >= 0);
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    assert(strlen(path) < sizeof(address.sun_path));
    strcpy(address.sun_path, path);
    assert(bind(listener, (struct sockaddr *)&address, sizeof(address)) == 0);
    assert(start_qmux_listener(listener) == 0);

    client = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(client >= 0);
    assert(connect(client, (struct sockaddr *)&address, sizeof(address)) == 0);
    ready.fd = listener; ready.events = POLLIN; ready.revents = 0;
    assert(poll(&ready, 1, 1000) == 1);
    assert(ready.revents & POLLIN);
    accepted = accept(listener, NULL, NULL);
    assert(accepted >= 0);
    close(accepted); close(client); close(listener); unlink(path);

    assert(pipe(pipe_fds) == 0);
    errno = 0;
    assert(start_qmux_listener(pipe_fds[0]) == -1);
    assert(errno == ENOTSOCK);
    close(pipe_fds[0]); close(pipe_fds[1]);
}

static size_t make_ctl_request(struct connection *connection, unsigned char *packet,
                               unsigned message, unsigned transaction,
                               const unsigned char *tlvs, size_t tlv_size)
{
    struct qmuxd_header header;
    unsigned char qmi[128];
    size_t qmi_size = 6 + tlv_size;
    memset(&header, 0, sizeof(header));
    header.length = (uint16_t)(sizeof(header) + qmi_size);
    header.client_id = connection->id;
    header.message = QMUXD_RAW_QMI_CTL;
    header.client_id_again = connection->id;
    header.transaction = (uint16_t)transaction;
    qmi[0] = 0; qmi[1] = (unsigned char)transaction;
    put_le16(qmi + 2, message); put_le16(qmi + 4, (unsigned)tlv_size);
    if (tlv_size) memcpy(qmi + 6, tlvs, tlv_size);
    memcpy(packet, &header, sizeof(header));
    memcpy(packet + sizeof(header), qmi, qmi_size);
    memcpy(connection->input, packet, sizeof(header) + qmi_size);
    connection->input_size = sizeof(header) + qmi_size;
    return sizeof(header) + qmi_size;
}

static size_t make_if_request(struct connection *connection,
                                       unsigned char *packet,
                                       const unsigned char *payload,
                                       size_t payload_size,
                              unsigned message, unsigned transaction)
{
    struct qmuxd_header header;
    size_t size = sizeof(header) + payload_size;
    memset(&header, 0, sizeof(header));
    header.length = (uint16_t)size;
    header.client_id = connection->id;
    header.message = message;
    header.client_id_again = connection->id;
    header.transaction = transaction;
    header.channel = 0xffffffffu;
    memcpy(packet, &header, sizeof(header));
    if (payload_size) memcpy(packet + sizeof(header), payload, payload_size);
    memcpy(connection->input, packet, size);
    connection->input_size = size;
    return size;
}

static size_t read_packet(int fd, unsigned char *packet, size_t capacity)
{
    unsigned char prefix[2];
    size_t length;
    size_t done = 0;
    while (done < sizeof(prefix)) {
        ssize_t n = read(fd, prefix + done, sizeof(prefix) - done);
        assert(n > 0); done += (size_t)n;
    }
    length = get_le16(prefix);
    assert(length >= QMUXD_HEADER_SIZE && length <= capacity);
    memcpy(packet, prefix, sizeof(prefix)); done = sizeof(prefix);
    while (done < length) {
        ssize_t n = read(fd, packet + done, length - done);
        assert(n > 0); done += (size_t)n;
    }
    return length;
}

static const unsigned char *response_tlv(const unsigned char *packet, size_t size,
                                         unsigned type, size_t *value_size)
{
    struct qmuxd_header header;
    assert(size >= QMUXD_HEADER_SIZE + 6);
    memcpy(&header, packet, sizeof(header));
    assert(header.length == size);
    return find_tlv(packet + QMUXD_HEADER_SIZE, size - QMUXD_HEADER_SIZE,
                    type, value_size);
}

static void reset_connection_fixture(struct connection *connection, int fd)
{
    memset(connection, 0, sizeof(*connection));
    connection->fd = fd; connection->id = 0x12345678u;
    for (unsigned i = 0; i < QMUXD_MAX_CLIENTS; ++i)
        connection->clients[i].link.fd = -1;
}

static void test_allocate_and_release(void)
{
    int sockets[2];
    struct connection connection;
    struct qmuxd_header header;
    unsigned char request[128], response[256];
    unsigned char alloc[] = {1, 1, 0, 0x21};
    unsigned char release[] = {1, 2, 0, 0x21, 1};
    size_t size, value_size;
    const unsigned char *value;
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    reset_connection_fixture(&connection, sockets[0]);
    make_ctl_request(&connection, request, QMI_CTL_GET_CLIENT_ID, 7, alloc, sizeof(alloc));
    assert(process_input(&connection) == 0);
    assert(connection.clients[0].used && connection.clients[0].service == 0x21 &&
           connection.clients[0].client == 1);
    size = read_packet(sockets[1], response, sizeof(response));
    memcpy(&header, response, sizeof(header));
    assert(header.client_id == connection.id && header.message == QMUXD_WRITE_QMI_SDU &&
           header.transaction == 7 && header.service == 0 && header.qmi_client == 0);
    assert(response[QMUXD_HEADER_SIZE] == 1 && response[QMUXD_HEADER_SIZE + 1] == 7);
    assert(get_le16(response + QMUXD_HEADER_SIZE + 2) == QMI_CTL_GET_CLIENT_ID);
    value = response_tlv(response, size, 2, &value_size);
    assert(value && value_size == 4 && get_le16(value) == 0 && get_le16(value + 2) == 0);
    value = response_tlv(response, size, 1, &value_size);
    assert(value && value_size == 2 && value[0] == 0x21 && value[1] == 1);

    make_ctl_request(&connection, request, QMI_CTL_RELEASE_CLIENT_ID, 8,
                     release, sizeof(release));
    assert(process_input(&connection) == 0);
    assert(!connection.clients[0].used && connection.clients[0].link.fd == -1);
    size = read_packet(sockets[1], response, sizeof(response));
    value = response_tlv(response, size, 1, &value_size);
    assert(value && value_size == 2 && value[0] == 0x21 && value[1] == 1);
    close(sockets[0]); close(sockets[1]);
}

static void test_set_data_format(void)
{
    int sockets[2];
    struct connection connection;
    unsigned char request[128], response[256];
    unsigned char tlvs[] = {1, 1, 0, 1, 0x10, 2, 0, 2, 0};
    const unsigned char *value;
    size_t size, value_size;
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    reset_connection_fixture(&connection, sockets[0]);
    make_ctl_request(&connection, request, 0x0026, 9, tlvs, sizeof(tlvs));
    assert(process_input(&connection) == 0);
    size = read_packet(sockets[1], response, sizeof(response));
    assert(response[QMUXD_HEADER_SIZE] == 1 && response[QMUXD_HEADER_SIZE + 1] == 9);
    value = response_tlv(response, size, 2, &value_size);
    assert(value && value_size == 4 && get_le16(value) == 0);
    value = response_tlv(response, size, 0x10, &value_size);
    assert(value && value_size == 2 && get_le16(value) == 2);
    close(sockets[0]); close(sockets[1]);
}

static void test_power_up_init_handshake(void)
{
    int sockets[2];
    struct connection connection;
    struct qmuxd_header response_header;
    unsigned char payload[QMUXD_IF_PAYLOAD_SIZE];
    unsigned char request[QMUXD_HEADER_SIZE + QMUXD_IF_PAYLOAD_SIZE];
    unsigned char response[QMUXD_HEADER_SIZE + QMUXD_IF_PAYLOAD_SIZE];
    size_t size;
    for (size_t i = 0; i < sizeof(payload); ++i)
        payload[i] = (unsigned char)(i * 37u + 11u);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    reset_connection_fixture(&connection, sockets[0]);
    make_if_request(&connection, request, payload, sizeof(payload), 4, 0x12343456u);
    assert(process_input(&connection) == 0);
    size = read_packet(sockets[1], response, sizeof(response));
    assert(size == sizeof(response));
    memcpy(&response_header, response, sizeof(response_header));
    /* Type 4 reaches the donor's IF waiter. Type 0 goes to its data callback. */
    assert(get_le16(response + 8) == 4);
    assert(response_header.client_id == connection.id &&
           response_header.client_id_again == connection.id);
    assert(response_header.transaction == 0x12343456u);
    assert(response_header.channel == 0xffffffffu);
    assert(response_header.service == 0 && response_header.qmi_client == 0);
    assert(response_header.system_error == 0 && response_header.qmi_error == 0);
    for (size_t i = sizeof(response_header); i < sizeof(response); ++i)
        assert(response[i] == 0);
    close(sockets[0]); close(sockets[1]);

    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    reset_connection_fixture(&connection, sockets[0]);
    make_if_request(&connection, request, payload, sizeof(payload) - 1, 4, 0x3457);
    assert(process_input(&connection) == -1);
    close(sockets[0]); close(sockets[1]);
}

static void test_donor_if_service_setup(void)
{
    int sockets[2];
    struct connection connection;
    struct qmuxd_header header;
    unsigned char payload[856] = {0};
    unsigned char request[40 + sizeof(payload)], response[sizeof(request)];
    const unsigned char *versions = response + 40;
    unsigned saw_imss = 0;
    const unsigned char service_request[] = {0, 0x37, 0, 0x20, 0, 0, 0};

    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    reset_connection_fixture(&connection, sockets[0]);
    make_if_request(&connection, request, payload, sizeof(payload), 10, 2);
    assert(process_input(&connection) == 0);
    assert(read_packet(sockets[1], response, sizeof(response)) == sizeof(response));
    memcpy(&header, response, sizeof(header));
    assert(header.message == 10 && header.transaction == 2 && header.system_error == 0);
    assert(get_le32(versions) > 1 && get_le32(versions) <= (sizeof(payload) - 4) / 6);
    for (unsigned i = 0; i < get_le32(versions); ++i) {
        const unsigned char *row = versions + 4 + i * 6;
        if (row[0] != 0x12) continue;
        assert(row[1] == 0 && get_le16(row + 2) == 1 && get_le16(row + 4) == 0);
        saw_imss = 1;
    }
    assert(saw_imss);

    payload[0] = 0x12;
    make_if_request(&connection, request, payload, sizeof(payload), 1, 3);
    assert(process_input(&connection) == 0);
    assert(read_packet(sockets[1], response, sizeof(response)) == sizeof(response));
    memcpy(&header, response, sizeof(header));
    assert(header.message == 1 && header.transaction == 3 && header.system_error == 0);
    assert(connection.clients[0].service == 0x12 && response[40] == connection.clients[0].client);

    header.length = 40 + sizeof(service_request);
    header.message = 0;
    header.transaction = 0;
    header.service = 0x12;
    header.qmi_client = response[40];
    memcpy(request, &header, sizeof(header));
    memcpy(request + 40, service_request, sizeof(service_request));
    assert(handle_request(&connection, request, header.length) == 0);
    assert(last_tx_service == 0x12 && last_tx_transaction == 0x37);

    payload[4] = header.qmi_client;
    make_if_request(&connection, request, payload, sizeof(payload), 2, 4);
    assert(process_input(&connection) == 0);
    assert(read_packet(sockets[1], response, sizeof(response)) == sizeof(response));
    assert(get_le16(response + 8) == 2 && !connection.clients[0].used);
    close(sockets[0]); close(sockets[1]);
}

static void test_version_list(void)
{
    int sockets[2];
    struct connection connection;
    unsigned char request[128], response[512];
    size_t size, value_size;
    const unsigned char *value;
    unsigned count, saw_ctl = 0, saw_voice_v2 = 0;
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    reset_connection_fixture(&connection, sockets[0]);
    make_ctl_request(&connection, request, QMI_CTL_GET_VERSION_INFO, 10, NULL, 0);
    assert(process_input(&connection) == 0);
    size = read_packet(sockets[1], response, sizeof(response));
    value = response_tlv(response, size, 1, &value_size);
    assert(value && value_size >= 6 && value_size == 1 + (size_t)value[0] * 5);
    count = value[0];
    for (unsigned i = 0; i < count; ++i) {
        const unsigned char *entry = value + 1 + i * 5;
        unsigned service = entry[0];
        if (service == 0 && get_le16(entry + 1) == 1 && get_le16(entry + 3) == 0) saw_ctl = 1;
        if (service == 9 && get_le16(entry + 1) == 2 && get_le16(entry + 3) == 0) saw_voice_v2 = 1;
    }
    assert(saw_ctl && saw_voice_v2);
    close(sockets[0]); close(sockets[1]);
}

int main(void)
{
    test_listener_activation();
    test_allocate_and_release();
    test_set_data_format();
    test_power_up_init_handshake();
    test_donor_if_service_setup();
    test_version_list();
    return 0;
}
