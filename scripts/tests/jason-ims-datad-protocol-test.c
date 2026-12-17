/* Exercise the MIUI DPL socket adapter without a modem or Android image. */
#include <assert.h>
#include <arpa/inet.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include "ims_datad.h"
#include "dcm_runtime.h"
#include "data.h"

static pthread_mutex_t counts_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned acquire_count, release_count, ready_count;
static unsigned link_queries;

int jason_dcm_get_link_local(struct in6_addr *address, unsigned wait_seconds)
{
    assert(wait_seconds == 2);
    if (link_queries++ == 1) return -1;
    assert(inet_pton(AF_INET6, "fe80::1234", address) == 1);
    return 0;
}


int __android_log_print(int priority, const char *tag, const char *fmt, ...)
{
    (void)priority; (void)tag; (void)fmt;
    return 0;
}

int property_set(const char *key, const char *value)
{
    if (strcmp(key, "sys.jason.ims.datad.ready") || strcmp(value, "1")) return -1;
    pthread_mutex_lock(&counts_lock);
    ++ready_count;
    pthread_mutex_unlock(&counts_lock);
    return 0;
}

int jd_datad_acquire(struct jd_modem_link *link)
{
    pthread_mutex_lock(&counts_lock);
    ++acquire_count;
    pthread_mutex_unlock(&counts_lock);
    strcpy(link->ifname, "rmnet_imsll0");
    assert(inet_pton(AF_INET6, "fe80::5678", link->ipv6) == 1);
    return 0;
}

int jd_datad_release(void)
{
    pthread_mutex_lock(&counts_lock);
    ++release_count;
    pthread_mutex_unlock(&counts_lock);
    return 0;
}

static unsigned count_value(unsigned *value)
{
    unsigned result;
    pthread_mutex_lock(&counts_lock);
    result = *value;
    pthread_mutex_unlock(&counts_lock);
    return result;
}

static void put32(unsigned char *p, unsigned value)
{
    p[0] = (unsigned char)value;
    p[1] = (unsigned char)(value >> 8);
    p[2] = (unsigned char)(value >> 16);
    p[3] = (unsigned char)(value >> 24);
}

static unsigned get32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) |
           ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

static unsigned get16(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static void send_all(int fd, const void *buffer, size_t size)
{
    const unsigned char *p = buffer;
    while (size) {
        ssize_t count = send(fd, p, size, 0);
        assert(count > 0);
        p += count;
        size -= (size_t)count;
    }
}

static void receive_all(int fd, void *buffer, size_t size)
{
    unsigned char *p = buffer;
    while (size) {
        ssize_t count = recv(fd, p, size, 0);
        assert(count > 0);
        p += count;
        size -= (size_t)count;
    }
}

static void request_link_local(int fd, unsigned sequence, int available)
{
    unsigned char request[12] = {0}, reply[12 + 60];
    put32(request, 5);
    put32(request + 4, sequence);
    send_all(fd, request, sizeof(request));
    receive_all(fd, reply, sizeof(reply));
    assert(get32(reply) == 5 && get32(reply + 4) == sequence && get32(reply + 8) == 60);
    if (available) {
        assert(get32(reply + 12) == sizeof("fe80::1234"));
        assert(get32(reply + 20) == 1 && !strcmp((char *)reply + 24, "fe80::1234"));
    } else {
        assert(get32(reply + 12) == 0);
        assert(get32(reply + 20) == 0xfff5 && reply[24] == 0);
    }
}

static void request_get_handle(int fd, unsigned sequence, unsigned rat,
                               unsigned *handle, unsigned *status)
{
    unsigned char frame[12 + 116 + 1] = {0};
    unsigned char reply[12 + 16 + 1];
    put32(frame, 0);
    put32(frame + 4, sequence);
    put32(frame + 8, 116);
    put32(frame + 12, 7);
    put32(frame + 16, rat);
    put32(frame + 20, 2);
    put32(frame + 24, 0);
    send_all(fd, frame, sizeof(frame));
    receive_all(fd, reply, sizeof(reply));
    assert(get32(reply) == 0 && get32(reply + 4) == sequence);
    assert(get32(reply + 8) == 16 && reply[28] == 0);
    *handle = get32(reply + 12);
    /* The donor reads the low half of the word at frame offset 20. */
    assert(get32(reply + 16) == 0);
    *status = get16(reply + 20);
}

static void request_fixed(int fd, unsigned id, unsigned sequence,
                          unsigned handle)
{
    unsigned char frame[12 + 16 + 1] = {0};
    unsigned char reply[12 + 16 + 1];
    put32(frame, id);
    put32(frame + 4, sequence);
    put32(frame + 8, 16);
    put32(frame + 12, handle);
    send_all(fd, frame, sizeof(frame));
    if (id == 1) {
        unsigned char queued[128];
        assert(recv(fd, queued, sizeof(reply), MSG_PEEK | MSG_WAITALL) == sizeof(reply));
        /* Reproduce the donor pausing before its next one-frame read. */
        struct timespec delay = {0, 30000000};
        nanosleep(&delay, NULL);
        assert(recv(fd, queued, sizeof(queued), MSG_PEEK | MSG_DONTWAIT) == sizeof(reply));
    }
    receive_all(fd, reply, sizeof(reply));
    assert(get32(reply) == id && get32(reply + 4) == sequence);
    assert(get32(reply + 8) == 16 && get32(reply + 12) == handle);
    assert(get16(reply + 20) == 1 && reply[28] == 0);
}

static void expect_event(int fd, unsigned handle, unsigned event)
{
    unsigned char frame[12 + 84 + 1];
    const unsigned char *body;
    receive_all(fd, frame, sizeof(frame));
    body = frame + 12;
    assert(get32(frame) == 4 && get32(frame + 8) == 84 && frame[96] == 0);
    assert(get32(body) == handle && get32(body + 4) == event);
    assert(get32(body + 8) == (event == 2));
    if (event == 2) {
        assert(!strcmp((const char *)body + 16, "rmnet_imsll0"));
        assert(!strcmp((const char *)body + 29, "fe80::5678"));
    }
}

static int connect_local(const char *path)
{
    struct sockaddr_un address;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(fd >= 0);
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    strcpy(address.sun_path, path);
    assert(connect(fd, (struct sockaddr *)&address, sizeof(address)) == 0);
    return fd;
}

int main(void)
{
    char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
    char fd_text[24];
    struct sockaddr_un address;
    unsigned handle, status;
    int listener, client, accepting;
    socklen_t accepting_size = sizeof(accepting);
    snprintf(path, sizeof(path), "/tmp/jason-datad-%ld.sock", (long)getpid());
    unlink(path);
    listener = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(listener >= 0);
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    strcpy(address.sun_path, path);
    assert(bind(listener, (struct sockaddr *)&address, sizeof(address)) == 0);
    assert(getsockopt(listener, SOL_SOCKET, SO_ACCEPTCONN, &accepting,
                      &accepting_size) == 0 && accepting == 0);
    snprintf(fd_text, sizeof(fd_text), "%d", listener);
    assert(setenv("ANDROID_SOCKET_ims_datad", fd_text, 1) == 0);
    assert(jason_datad_start(1) == 0);
    for (unsigned i = 0; i < 1000 && count_value(&ready_count) != 1; ++i) {
        struct timespec delay = {0, 1000000};
        nanosleep(&delay, NULL);
    }
    assert(count_value(&ready_count) == 1);
    accepting_size = sizeof(accepting);
    assert(getsockopt(listener, SOL_SOCKET, SO_ACCEPTCONN, &accepting,
                      &accepting_size) == 0 && accepting == 1);

    client = connect_local(path);
    request_link_local(client, 8, 1);
    request_link_local(client, 9, 0);
    assert(count_value(&acquire_count) == 0);
    request_get_handle(client, 10, 1, &handle, &status);
    assert(handle == 0 && status == 0xffff && count_value(&acquire_count) == 0);
    request_get_handle(client, 11, 0, &handle, &status);
    assert(handle == 1 && status == 1);
    request_fixed(client, 1, 12, handle);
    expect_event(client, handle, 2);
    assert(count_value(&acquire_count) == 1 && count_value(&release_count) == 0);
    request_fixed(client, 2, 13, handle);
    expect_event(client, handle, 3);
    request_fixed(client, 3, 14, handle);
    assert(count_value(&release_count) == 1);

    request_get_handle(client, 15, 0, &handle, &status);
    assert(handle == 2 && status == 1);
    request_fixed(client, 1, 16, handle);
    expect_event(client, handle, 2);
    close(client);
    for (unsigned i = 0; i < 1000 && count_value(&release_count) != 2; ++i) {
        struct timespec delay = {0, 1000000};
        nanosleep(&delay, NULL);
    }
    assert(count_value(&release_count) == 2);
    close(listener);
    unlink(path);
    puts("PASS init-bound socket listen/readiness order, DPL framing, modem link-local query, profile gate, modem-local lease and address-present event layout");
    return 0;
}
