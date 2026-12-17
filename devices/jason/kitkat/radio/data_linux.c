/* Kernel-facing part of the owned KitKat data path. No route operations. */
#include "data.h"
#include "rmnet.h"
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <net/if.h>
#include <netinet/in.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/if_addr.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>
#include <stdarg.h>
#include <android/log.h>
#include <dirent.h>
#ifndef NLM_F_DUMP_INTR
/* KitKat's sanitized headers predate this flag used by the stock kernel. */
#define NLM_F_DUMP_INTR 0x10
#endif

void jd_log(const char *format, ...)
{
    va_list args; va_start(args, format);
    (void)__android_log_vprint(ANDROID_LOG_INFO, "JASON-DATA", format, args);
    va_end(args);
}

int jd_lock(void)
{
    struct stat st; struct flock lock;
    int fd = open("/data/local/tmp/jason-ims-bearer.lock",
                  O_CREAT | O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    memset(&lock, 0, sizeof(lock)); lock.l_type = F_WRLCK; lock.l_whence = SEEK_SET;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid || st.st_nlink != 1 ||
        fchmod(fd, 0600) || fcntl(fd, F_SETLK, &lock)) { close(fd); return -1; }
    return fd;
}
void jd_unlock(int fd) { if (fd >= 0) close(fd); }
int jd_idle(void)
{
    DIR *directory = opendir("/sys/class/net"); struct dirent *item;
    if (!directory) return -1;
    int rc = 0;
    errno = 0;
    while ((item = readdir(directory)))
        if (!strncmp(item->d_name, "rmnet", 5) && strcmp(item->d_name, JRN_PHYSICAL)) { rc = -1; break; }
    if (errno) rc = -1;
    closedir(directory);
    if (rc) return -1;
    int fd = socket(AF_INET, SOCK_DGRAM, 0); struct ifreq req;
    if (fd < 0) return -1;
    memset(&req, 0, sizeof(req)); strcpy(req.ifr_name, JRN_PHYSICAL);
    rc = ioctl(fd, SIOCGIFFLAGS, &req);
    if (!rc && (req.ifr_flags & IFF_UP)) rc = -1;
    close(fd); return rc;
}
static int usable4(const unsigned char *p)
{ return p[0] && p[0] != 127 && p[0] < 224 && !(p[0] == 169 && p[1] == 254); }
static int usable6(const unsigned char *p)
{ return (p[0] & 0xe0) == 0x20 || (p[0] & 0xfe) == 0xfc; }

static int ack(int fd, struct sockaddr_nl *nl, unsigned sequence)
{
    unsigned char bytes[256];
    struct pollfd pfd = {fd,POLLIN,0};
    struct iovec iov = {bytes,sizeof(bytes)}; struct msghdr msg;
    int ready = poll(&pfd, 1, 2000);
    if (ready <= 0 || pfd.revents != POLLIN) { errno = ready ? EIO : ETIMEDOUT; return -1; }
    memset(&msg, 0, sizeof(msg)); msg.msg_name = nl; msg.msg_namelen = sizeof(*nl);
    msg.msg_iov = &iov; msg.msg_iovlen = 1;
    ssize_t n = recvmsg(fd, &msg, MSG_DONTWAIT);
    struct nlmsghdr h; struct nlmsgerr e;
    if (n < (ssize_t)(sizeof(h) + sizeof(e)) || msg.msg_namelen != sizeof(*nl) ||
        nl->nl_family != AF_NETLINK || nl->nl_pid || nl->nl_groups ||
        (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) { errno = EPROTO; return -1; }
    memcpy(&h, bytes, sizeof(h)); memcpy(&e, bytes + sizeof(h), sizeof(e));
    if (h.nlmsg_len != (unsigned)n || h.nlmsg_type != NLMSG_ERROR ||
        h.nlmsg_seq != sequence || e.error > 0) { errno = EPROTO; return -1; }
    if (e.error) { errno = -e.error; return -1; }
    return 0;
}
static size_t attribute(unsigned char *p, unsigned type, const void *value, size_t size)
{
    size_t length = RTA_LENGTH(size), aligned = RTA_ALIGN(length);
    struct rtattr a = {length,type};
    memset(p, 0, aligned); memcpy(p, &a, sizeof(a)); memcpy(p + sizeof(a), value, size);
    return aligned;
}
/* RTM_GETADDR confirms the exact bytes/prefix and non-tentative state. */
static int readback(int fd, unsigned index, unsigned family, const unsigned char *address, unsigned width)
{
    struct { struct nlmsghdr h; struct ifaddrmsg a; } request;
    struct sockaddr_nl nl; unsigned matches = 0;
    memset(&request, 0, sizeof(request)); memset(&nl, 0, sizeof(nl)); nl.nl_family = AF_NETLINK;
    request.h.nlmsg_len = sizeof(request); request.h.nlmsg_type = RTM_GETADDR;
    request.h.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP; request.h.nlmsg_seq = 2;
    request.a.ifa_family = family;
    if (sendto(fd, &request, sizeof(request), MSG_DONTWAIT,
               (struct sockaddr *)&nl, sizeof(nl)) != sizeof(request)) { if (!errno) errno = EIO; return -1; }
    for (unsigned batch = 0; batch < 32; ++batch) {
        unsigned char bytes[8192]; struct pollfd pfd = {fd,POLLIN,0};
        struct iovec iov = {bytes,sizeof(bytes)}; struct msghdr msg;
        int ready = poll(&pfd, 1, 2000);
        if (ready <= 0 || pfd.revents != POLLIN) { errno = ready ? EIO : ETIMEDOUT; return -1; }
        memset(&msg, 0, sizeof(msg)); msg.msg_name = &nl; msg.msg_namelen = sizeof(nl);
        msg.msg_iov = &iov; msg.msg_iovlen = 1;
        ssize_t n = recvmsg(fd, &msg, MSG_DONTWAIT);
        if (n <= 0 || msg.msg_namelen != sizeof(nl) || nl.nl_family != AF_NETLINK ||
            nl.nl_pid || nl.nl_groups || (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) { errno = EPROTO; return -1; }
        size_t remaining = n, offset = 0;
        while (remaining >= sizeof(struct nlmsghdr)) {
            struct nlmsghdr h; memcpy(&h, bytes + offset, sizeof(h));
            if (h.nlmsg_seq != 2 || h.nlmsg_len < sizeof(h) || h.nlmsg_len > remaining ||
        NLMSG_ALIGN(h.nlmsg_len) > remaining || (h.nlmsg_flags & NLM_F_DUMP_INTR)) { errno = EPROTO; return -1; }
            if (h.nlmsg_type == NLMSG_DONE) {
                int error = 0;
                if (h.nlmsg_len != sizeof(h) && h.nlmsg_len != sizeof(h) + sizeof(error)) { errno = EPROTO; return -1; }
                if (h.nlmsg_len > sizeof(h)) memcpy(&error, bytes + offset + sizeof(h), sizeof(error));
                if (error) { errno = error < 0 ? -error : EPROTO; return -1; }
                if (matches != 1) { errno = EADDRNOTAVAIL; return -1; }
                return 0;
            }
            if (h.nlmsg_type != RTM_NEWADDR || h.nlmsg_len < NLMSG_LENGTH(sizeof(struct ifaddrmsg))) { errno = EPROTO; return -1; }
            struct ifaddrmsg a; memcpy(&a, bytes + offset + sizeof(h), sizeof(a));
            if (a.ifa_family == family && a.ifa_index == index) {
                if (a.ifa_prefixlen != width * 8 || a.ifa_scope != RT_SCOPE_UNIVERSE ||
                    (a.ifa_flags & 0x48)) { errno = EADDRNOTAVAIL; return -1; } /* tentative/DADFAILED */
                size_t pos = NLMSG_LENGTH(sizeof(a)); unsigned found = 0;
                while (pos + sizeof(struct rtattr) <= h.nlmsg_len) {
                    struct rtattr attr; memcpy(&attr, bytes + offset + pos, sizeof(attr));
                    if (attr.rta_len < sizeof(attr) || attr.rta_len > h.nlmsg_len - pos ||
                        (size_t)RTA_ALIGN(attr.rta_len) > h.nlmsg_len - pos) { errno = EPROTO; return -1; }
                    if (attr.rta_type == IFA_LOCAL || attr.rta_type == IFA_ADDRESS) {
                        if ((size_t)attr.rta_len != (size_t)RTA_LENGTH(width) ||
                            memcmp(bytes + offset + pos + sizeof(attr), address, width)) { errno = EADDRNOTAVAIL; return -1; }
                        ++found;
                    }
                    pos += RTA_ALIGN(attr.rta_len);
                }
                if (pos != h.nlmsg_len) { errno = EPROTO; return -1; }
                if (!found) { errno = EADDRNOTAVAIL; return -1; }
                ++matches;
            }
            size_t step = NLMSG_ALIGN(h.nlmsg_len); remaining -= step; offset += step;
        }
        if (remaining) { errno = EPROTO; return -1; }
    }
    errno = ELOOP; return -1;
}
int jd_configure(const struct jw_runtime *r)
{
    struct ifreq req; struct sockaddr_nl nl;
    struct { struct nlmsghdr h; struct ifaddrmsg a; unsigned char attrs[48]; } message;
    const unsigned char *address;
    const char *stage = "validate";
    unsigned family, width, index, flags = 0x202; /* NODAD|NOPREFIXROUTE */
    int ctl = -1, fd = -1, rc = -1, saved_errno = 0;
#define CHECK(call, name) do { stage = name; errno = 0; if (call) { if (!errno) errno = EIO; goto done; } } while (0)
    if (!r || !r->family.known || !r->mtu.known || r->mtu.value > 2000) { errno = EINVAL; goto done; }
    if (r->family.value == 4 && r->ipv4.known && r->ipv4.value &&
        usable4(r->ipv4_address) && r->mtu.value >= 576) {
        family = AF_INET; width = 4; address = r->ipv4_address;
        if (r->dns4_count.value > 2) { errno = EINVAL; goto done; }
        for (unsigned i = 0; i < r->dns4_count.value; ++i) if (!usable4(r->dns4_address[i])) { errno = EINVAL; goto done; }
    } else if (r->family.value == 6 && r->ipv6.known && r->ipv6.value &&
        usable6(r->ipv6_address) && r->mtu.value >= 1280) {
        family = AF_INET6; width = 16; address = r->ipv6_address;
        if (r->dns6_count.value > 2) { errno = EINVAL; goto done; }
        for (unsigned i = 0; i < r->dns6_count.value; ++i) if (!usable6(r->dns6_address[i])) { errno = EINVAL; goto done; }
    } else { errno = EINVAL; goto done; }
    ctl = socket(AF_INET, SOCK_DGRAM, 0); CHECK(ctl < 0, "socket-control");
    memset(&req, 0, sizeof(req)); strcpy(req.ifr_name, JRN_VIRTUAL);
    CHECK(ioctl(ctl, SIOCGIFFLAGS, &req), "get-link-flags");
    if (req.ifr_flags & IFF_UP) { errno = EBUSY; stage = "link-already-up"; goto done; }
    /* jason-p-oss creates rmnet VNDs as ARPHRD_RAWIP; POINTOPOINT is a
     * hardware-type flag and dev_change_flags does not permit setting it. */
    req.ifr_flags |= IFF_NOARP;
    CHECK(ioctl(ctl, SIOCSIFFLAGS, &req), "set-link-flags");
    CHECK(ioctl(ctl, SIOCGIFFLAGS, &req), "verify-link-flags");
    if (!(req.ifr_flags & IFF_NOARP) || (req.ifr_flags & IFF_UP)) { errno = EIO; stage = "link-flags-mismatch"; goto done; }
    CHECK(ioctl(ctl, SIOCGIFINDEX, &req), "get-interface-index");
    if (req.ifr_ifindex <= 0) { errno = ENODEV; stage = "invalid-interface-index"; goto done; }
    index = req.ifr_ifindex; req.ifr_mtu = r->mtu.value;
    CHECK(ioctl(ctl, SIOCSIFMTU, &req), "set-mtu");
    CHECK(ioctl(ctl, SIOCGIFMTU, &req), "get-mtu");
    if (req.ifr_mtu != (int)r->mtu.value) { errno = EIO; stage = "mtu-mismatch"; goto done; }
    fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE); CHECK(fd < 0, "netlink-socket");
    memset(&nl, 0, sizeof(nl)); nl.nl_family = AF_NETLINK;
    CHECK(bind(fd, (struct sockaddr *)&nl, sizeof(nl)), "netlink-bind");
    memset(&message, 0, sizeof(message));
    message.h.nlmsg_type = RTM_NEWADDR; message.h.nlmsg_seq = 1;
    message.h.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_EXCL;
    message.a.ifa_family = family; message.a.ifa_prefixlen = width * 8;
    message.a.ifa_index = index; message.a.ifa_flags = 2;
    size_t pos = attribute(message.attrs, IFA_ADDRESS, address, width);
    pos += attribute(message.attrs + pos, IFA_LOCAL, address, width);
    pos += attribute(message.attrs + pos, 8, &flags, 4); /* IFA_FLAGS */
    message.h.nlmsg_len = NLMSG_LENGTH(sizeof(message.a)) + pos;
    stage = "netlink-newaddr-send";
    errno = 0;
    if (sendto(fd, &message, message.h.nlmsg_len, MSG_DONTWAIT,
               (struct sockaddr *)&nl, sizeof(nl)) != (ssize_t)message.h.nlmsg_len) {
        if (!errno) errno = EIO;
        goto done;
    }
    CHECK(ack(fd, &nl, 1), "netlink-newaddr-ack");
    CHECK(readback(fd, index, family, address, width), "netlink-address-readback");
    rc = 0;
done:
    saved_errno = errno;
    if (rc) jd_log("interface configuration failed stage=%s errno=%d (%s)", stage, saved_errno, strerror(saved_errno));
    if (fd >= 0) close(fd);
    if (ctl >= 0) close(ctl);
    errno = saved_errno;
#undef CHECK
    return rc;
}
