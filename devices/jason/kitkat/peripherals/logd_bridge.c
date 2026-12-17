/* Receive Pie liblog text packets and forward them through KitKat liblog's
 * existing kmsg fallback. This is not a logd/logdr implementation. Kernel
 * credentials identify the sender; the old logger attributes the record
 * to this bridge, so include the original pid/uid/tid/time in the message.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cutils/sockets.h>
#include <android/log.h>
#include "logd_packet.h"

int main(void)
{
    int fd = android_get_control_socket("logdw"), enabled = 1;
    if (fd < 0 || setsockopt(fd, SOL_SOCKET, SO_PASSCRED, &enabled, sizeof(enabled)))
        return 1;
    for (;;) {
        unsigned char buffer[4080];
        union { struct cmsghdr align; unsigned char bytes[CMSG_SPACE(sizeof(struct ucred))]; } ancillary;
        struct iovec iov = {buffer, sizeof(buffer)};
        struct msghdr msg;
        struct cmsghdr *cmsg;
        struct ucred credentials;
        struct jason_log_packet packet;
        int have_credentials = 0;
        ssize_t size;
        char tag[144];
        memset(&msg, 0, sizeof(msg));
        msg.msg_iov = &iov; msg.msg_iovlen = 1;
        msg.msg_control = ancillary.bytes; msg.msg_controllen = sizeof(ancillary.bytes);
        size = recvmsg(fd, &msg, 0);
        if (size < 0) { if (errno == EINTR) continue; return 1; }
        if (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) continue;
        for (cmsg = CMSG_FIRSTHDR(&msg); cmsg; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
            if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_CREDENTIALS
                    && cmsg->cmsg_len >= CMSG_LEN(sizeof(credentials))) {
                memcpy(&credentials, CMSG_DATA(cmsg), sizeof(credentials));
                have_credentials = 1;
            }
        }
        if (!have_credentials || jason_log_parse(buffer, (size_t)size, &packet)) continue;
        snprintf(tag, sizeof(tag), "j64/%s", packet.tag);
        __android_log_print((int)packet.priority, tag,
            "pid=%d uid=%d tid=%u time=%u.%09u %s", (int)credentials.pid,
            (int)credentials.uid, (unsigned)packet.tid, packet.seconds,
            packet.nanoseconds, packet.message);
    }
}
