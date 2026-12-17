#include "rmnet.h"
#include <errno.h>
#include <sys/socket.h>
#include <linux/netlink.h>
#include <poll.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static int64_t now_ms(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return -1;
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
int jrn_open(struct jrn_state *s)
{
    struct sockaddr_nl a; socklen_t n = sizeof(a);
    memset(s, 0, sizeof(*s)); s->fd = socket(AF_NETLINK, SOCK_RAW, 31);
    if (s->fd < 0) return -1;
    memset(&a, 0, sizeof(a)); a.nl_family = AF_NETLINK;
    if (bind(s->fd, (struct sockaddr *)&a, sizeof(a)) ||
        getsockname(s->fd, (struct sockaddr *)&a, &n) || n != sizeof(a) ||
        a.nl_family != AF_NETLINK || !a.nl_pid || a.nl_groups) {
        jrn_close(s); return -1;
    }
    s->pid = a.nl_pid; return 0;
}
void jrn_close(struct jrn_state *s)
{ if (s->fd >= 0) close(s->fd); s->fd = -1; }
int jrn_exchange(struct jrn_state *s, const struct jrn_packet *q, struct jrn_packet *r)
{
    struct { struct nlmsghdr h; struct jrn_packet p; } out, in;
    struct sockaddr_nl a;
    int64_t deadline = now_ms();
    if (s->fd < 0 || !s->pid || deadline < 0) return -1;
    memset(&out, 0, sizeof(out)); memset(&a, 0, sizeof(a)); a.nl_family = AF_NETLINK;
    out.h.nlmsg_len = sizeof(out); out.h.nlmsg_type = NLMSG_DONE;
    out.h.nlmsg_flags = NLM_F_REQUEST; out.h.nlmsg_pid = s->pid;
    if (!++s->sequence) ++s->sequence;
    out.h.nlmsg_seq = s->sequence; out.p = *q;
    if (sendto(s->fd, &out, sizeof(out), MSG_DONTWAIT,
               (struct sockaddr *)&a, sizeof(a)) != sizeof(out)) return -1;
    deadline += 2000;
    for (;;) {
        struct pollfd pollfd = {s->fd, POLLIN, 0};
        struct iovec iov = {&in, sizeof(in)};
        struct msghdr msg;
        int64_t now = now_ms(); ssize_t n; int ready;
        if (now < 0 || now >= deadline) return -1;
        ready = poll(&pollfd, 1, (int)(deadline - now));
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0 || pollfd.revents != POLLIN) return -1;
        memset(&msg, 0, sizeof(msg)); memset(&a, 0, sizeof(a));
        msg.msg_name = &a; msg.msg_namelen = sizeof(a); msg.msg_iov = &iov; msg.msg_iovlen = 1;
        n = recvmsg(s->fd, &msg, MSG_DONTWAIT);
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (n != sizeof(in) || msg.msg_namelen != sizeof(a) || a.nl_family != AF_NETLINK ||
            a.nl_pid || a.nl_groups || (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) ||
            in.h.nlmsg_len != sizeof(in) || in.h.nlmsg_type != NLMSG_DONE ||
            in.h.nlmsg_seq != s->sequence || in.h.nlmsg_pid) return -1;
        *r = in.p; return 0;
    }
}
