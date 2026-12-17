#include "rmnet.h"
#include "wds.h"
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/if_addr.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static int address_readback(unsigned index, const char *ifname, unsigned link_local,
                            const struct jw_runtime *r)
{
    FILE *f = fopen("/proc/net/if_inet6", "r"); char line[256], hex[33], name[16], expected[33];
    unsigned idx, prefix, scope, flags; int found = 0;
    if (!f) return -1;
    for (unsigned i = 0; i < 16; ++i) snprintf(expected + i * 2, 3, "%02x", r->ipv6_address[i]);
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "%32s %x %x %x %x %15s", hex, &idx, &prefix, &scope, &flags, name) == 6 &&
            idx == index && !strcmp(name, ifname) && !strcmp(hex, expected) &&
            prefix == r->ipv6_prefix && scope == (link_local ? 0x20u : 0u) && !(flags & 0x48)) ++found;
    }
    int rc = ferror(f); fclose(f); return !rc && found == 1 ? 0 : -1;
}
static int disable_local_router_advertisements(void)
{
    static const char path[] = "/proc/sys/net/ipv6/conf/" JRN_LOCAL_VIRTUAL "/accept_ra";
    int value;
    FILE *file = fopen(path, "w");
    if (!file) return -1;
    int rc = fputs("0\n", file);
    if (fclose(file) || rc < 0) return -1;
    file = fopen(path, "r");
    if (!file) return -1;
    rc = fscanf(file, "%d", &value);
    fclose(file);
    if (rc == 1 && value == 0) return 0;
    errno = EIO;
    return -1;
}
int jrn_bind_ipv6(const struct jrn_state *s, const struct jw_runtime *r)
{
    struct ifreq req; struct sockaddr_nl nl;
    struct sockaddr_in6 local, readback;
    struct { struct nlmsghdr h; struct ifaddrmsg a; unsigned char attrs[48]; } message;
    unsigned char reply[512]; unsigned index;
    const char *ifname = s->link_local ? JRN_LOCAL_VIRTUAL : JRN_VIRTUAL;
    int is_link_local = r->ipv6_address[0] == 0xfe && (r->ipv6_address[1] & 0xc0) == 0x80;
    int ctl = -1, fd = -1, udp = -1, rc = -1;
    if ((!s->associated && !s->link_local) || !s->vnd || !s->physical_ep || !s->virtual_ep || s->uncertain ||
        !r->family.known || r->family.value != 6 || !r->ipv6.known || !r->ipv6.value ||
        !r->ipv6_prefix || r->ipv6_prefix > 128 ||
        (s->link_local ? (!is_link_local || r->ipv6_prefix != 64) : ((r->ipv6_address[0] & 0xe0) != 0x20 ||
         !r->pcscf_v6.known || !r->pcscf_v6.value)) || !r->mtu.known ||
        r->mtu.value < 1280 || r->mtu.value > 2000) { errno = EINVAL; return -1; }
    ctl = socket(AF_INET, SOCK_DGRAM, 0);
    if (ctl < 0) goto done;
    memset(&req, 0, sizeof(req)); strcpy(req.ifr_name, ifname);
    if (ioctl(ctl, SIOCGIFFLAGS, &req) || (req.ifr_flags & IFF_UP)) goto done;
    /* Router advertisements may arrive from the modem immediately on UP. */
    if (s->link_local && disable_local_router_advertisements()) goto done;
    if (ioctl(ctl, SIOCGIFINDEX, &req) || req.ifr_ifindex <= 0) goto done;
    index = req.ifr_ifindex;
    req.ifr_mtu = r->mtu.value;
    if (ioctl(ctl, SIOCSIFMTU, &req) || ioctl(ctl, SIOCGIFMTU, &req) ||
        req.ifr_mtu != (int)r->mtu.value) goto done;
    fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE);
    if (fd < 0) goto done;
    memset(&nl, 0, sizeof(nl)); nl.nl_family = AF_NETLINK;
    if (bind(fd, (struct sockaddr *)&nl, sizeof(nl))) goto done;
    memset(&message, 0, sizeof(message)); message.h.nlmsg_len = sizeof(message);
    message.h.nlmsg_type = RTM_NEWADDR; message.h.nlmsg_seq = 1;
    message.h.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_EXCL;
    message.a.ifa_family = AF_INET6; message.a.ifa_prefixlen = r->ipv6_prefix;
    message.a.ifa_index = index; message.a.ifa_flags = 2; /* IFA_F_NODAD */
    if (s->link_local) message.a.ifa_scope = RT_SCOPE_LINK;
    /* RTA header len/type, with two full byte-array address attributes. */
    jrn_put16(message.attrs, 20); jrn_put16(message.attrs + 2, IFA_ADDRESS);
    memcpy(message.attrs + 4, r->ipv6_address, 16);
    jrn_put16(message.attrs + 20, 20); jrn_put16(message.attrs + 22, IFA_LOCAL);
    memcpy(message.attrs + 24, r->ipv6_address, 16);
    jrn_put16(message.attrs + 40, 8); jrn_put16(message.attrs + 42, 8); /* IFA_FLAGS */
    /* The local lane needs its scoped on-link route. Global IMS diagnostics
     * keep NOPREFIXROUTE to avoid changing the system's global routing. */
    jrn_put32(message.attrs + 44, s->link_local ? 0x2u : 0x202u);
    if (sendto(fd, &message, sizeof(message), MSG_DONTWAIT,
               (struct sockaddr *)&nl, sizeof(nl)) != sizeof(message)) goto done;
    struct pollfd pfd = {fd, POLLIN, 0};
    int ready = poll(&pfd, 1, 2000);
    if (ready <= 0 || pfd.revents != POLLIN) { errno = ready ? EIO : ETIMEDOUT; goto done; }
    struct iovec iov = {reply, sizeof(reply)}; struct msghdr msg;
    memset(&msg, 0, sizeof(msg)); msg.msg_name = &nl; msg.msg_namelen = sizeof(nl);
    msg.msg_iov = &iov; msg.msg_iovlen = 1;
    ssize_t size = recvmsg(fd, &msg, MSG_DONTWAIT);
    if (size < (ssize_t)(sizeof(struct nlmsghdr) + sizeof(struct nlmsgerr)) ||
        msg.msg_namelen != sizeof(nl) || nl.nl_family != AF_NETLINK || nl.nl_pid || nl.nl_groups ||
        (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) { errno = EPROTO; goto done; }
    struct nlmsghdr h; struct nlmsgerr error;
    memcpy(&h, reply, sizeof(h)); memcpy(&error, reply + sizeof(h), sizeof(error));
    if (h.nlmsg_len != (unsigned)size || h.nlmsg_type != NLMSG_ERROR || h.nlmsg_seq != 1 ||
        error.error > 0) { errno = EPROTO; goto done; }
    if (error.error) { errno = -error.error; goto done; }
    if (address_readback(index, ifname, s->link_local, r)) { errno = EADDRNOTAVAIL; goto done; }
    udp = socket(AF_INET6, SOCK_DGRAM, 0);
    if (udp < 0) goto done;
    memset(&local, 0, sizeof(local)); local.sin6_family = AF_INET6;
    memcpy(&local.sin6_addr, r->ipv6_address, 16);
    if (s->link_local) local.sin6_scope_id = index;
    socklen_t length = sizeof(readback);
    if (bind(udp, (struct sockaddr *)&local, sizeof(local)) ||
        getsockname(udp, (struct sockaddr *)&readback, &length) || length != sizeof(readback) ||
        readback.sin6_scope_id != local.sin6_scope_id ||
        memcmp(&local.sin6_addr, &readback.sin6_addr, 16)) goto done;
    rc = 0;
done:;
    int saved = errno;
    if (udp >= 0) close(udp);
    if (fd >= 0) close(fd);
    if (ctl >= 0) close(ctl);
    errno = saved; return rc;
}
