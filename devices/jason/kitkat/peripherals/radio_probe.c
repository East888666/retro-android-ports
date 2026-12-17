/* Query the real, already-ONLINE modem version without enabling KitKat RIL.
 * Manual/disabled diagnostic: no radio power, registration, SIM/PIN, EFS,
 * NV, calls, data sessions, security rules or modem votes are changed.
 */
#define LOG_TAG "jason-radio"
#include <errno.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <cutils/log.h>
#include <cutils/properties.h>
#include "radio_protocol.h"

extern int jason_ipc_storage_ready(void);

/* Layout from Xiaomi jason-p-oss include/uapi/linux/msm_ipc.h. Keep normal
 * 32-bit alignment, including padding before address and before the union.
 * This 20-byte sockaddr is the same for ARM32 and AArch64.
 */
struct jason_ipc_sockaddr {
    unsigned short family;
    struct {
        unsigned char type;
        union {
            struct { uint32_t node, port; } id;
            struct { uint32_t service, instance; } name;
        } value;
    } address;
    unsigned char reserved;
};
typedef char jason_ipc_size_check[sizeof(struct jason_ipc_sockaddr) == 20 ? 1 : -1];
typedef char jason_ipc_offset_check[offsetof(struct jason_ipc_sockaddr, address.value) == 8 ? 1 : -1];

static int64_t monotonic_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return -1;
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int ready(void)
{
    char value[PROPERTY_VALUE_MAX];
    if (geteuid() != 0) return 0;
    property_get("sys.jason.ipc.ready", value, "");
    if (strcmp(value, "1")) return 0;
    property_get("sys.jason.periph.state", value, "");
    if (strcmp(value, "voted")) return 0;
    property_get("vendor.peripheral.modem.state", value, "");
    return !strcmp(value, "ONLINE") && !jason_ipc_storage_ready();
}

static int query(char *version, size_t capacity)
{
    struct jason_ipc_sockaddr target, sender;
    const unsigned char request[] = {0, 1, 0, 0x23, 0, 0, 0};
    unsigned char response[1024];
    FILE *table;
    int fd, result = -1;
    int64_t deadline, now;
    version[0] = 0;
    if (!ready()) {
        ALOGE("requires root, completed stock IRSC, live storage providers and ONLINE/voted modem");
        return -1;
    }
    memset(&target, 0, sizeof(target));
    table = fopen("/sys/kernel/debug/msm_ipc_router/dump_servers", "r");
    if (!table) return -1;
    result = jason_dms_endpoint(table, &target.address.value.id.node,
                               &target.address.value.id.port);
    fclose(table);
    if (result) { ALOGE("no unique modem DMS v1 endpoint"); return -1; }
    target.family = 27; target.address.type = 2;
    fd = socket(27, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    /* IRSC readiness is mandatory: this kernel waits uninterruptibly for
     * IRSC even for MSG_DONTWAIT. A userspace timeout cannot fix that.
     */
    result = -1;
    if (sendto(fd, request, sizeof(request), MSG_DONTWAIT,
               (struct sockaddr *)&target, sizeof(target)) != (ssize_t)sizeof(request)) goto out;
    now = monotonic_ms();
    if (now < 0) goto out;
    deadline = now + 3000;
    for (;;) {
        struct pollfd waitfd = {fd, POLLIN, 0};
        struct iovec iov = {response, sizeof(response)};
        struct msghdr message;
        ssize_t size;
        int status;
        now = monotonic_ms();
        if (now < 0 || now >= deadline) break;
        status = poll(&waitfd, 1, (int)(deadline - now));
        if (status < 0 && errno == EINTR) continue;
        if (status <= 0 || !(waitfd.revents & POLLIN)) break;
        memset(&message, 0, sizeof(message));
        memset(&sender, 0, sizeof(sender));
        message.msg_name = &sender; message.msg_namelen = sizeof(sender);
        message.msg_iov = &iov; message.msg_iovlen = 1;
        size = recvmsg(fd, &message, MSG_DONTWAIT);
        if (size < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (size <= 0) break;
        if (message.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) continue;
        if (message.msg_namelen != sizeof(sender) || sender.family != 27 ||
            sender.address.type != 2 || sender.address.value.id.node != target.address.value.id.node ||
            sender.address.value.id.port != target.address.value.id.port) continue;
        if (jason_qmi_revision(response, (size_t)size, 1, version, capacity)) continue;
        result = 0;
        break;
    }
out:
    close(fd);
    return result;
}

int main(int argc, char **argv)
{
    char version[PROPERTY_VALUE_MAX];
    int publish = argc == 2 && !strcmp(argv[1], "--publish-baseband");
    if (argc != 1 && !publish) {
        fprintf(stderr, "usage: jason-radio-probe [--publish-baseband]\n");
        return 2;
    }
    if (query(version, sizeof(version))) {
        ALOGE("DMS version query failed; existing baseband property unchanged");
        return 1;
    }
    if (publish && property_set("gsm.version.baseband", version)) {
        ALOGE("could not publish the queried version");
        return 1;
    }
    puts(version);
    ALOGI("real DMS revision received; RIL/SIM/voice/data remain unimplemented");
    return 0;
}
