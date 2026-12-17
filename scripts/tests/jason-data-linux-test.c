/* Exercise native address messages/readback without touching host networking. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <net/if.h>
#include <netinet/in.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/if_addr.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <string.h>
static int fake_socket(int,int,int);
static int fake_ioctl(int,unsigned long,...);
static int fake_close(int);
static int fake_bind(int,const struct sockaddr *,socklen_t);
static ssize_t fake_sendto(int,const void *,size_t,int,const struct sockaddr *,socklen_t);
static ssize_t fake_recvmsg(int,struct msghdr *,int);
static int fake_poll(struct pollfd *,nfds_t,int);
#define socket fake_socket
#define ioctl fake_ioctl
#define close fake_close
#define bind fake_bind
#define sendto fake_sendto
#define recvmsg fake_recvmsg
#define poll fake_poll
#include "../../devices/jason/kitkat/radio/data_linux.c"
#undef socket
#undef ioctl
#undef close
#undef bind
#undef sendto
#undef recvmsg
#undef poll
int __android_log_vprint(int p,const char *tag,const char *f,va_list args)
{ (void)p;(void)tag;(void)f;(void)args; return 0; }
static unsigned opens, closes, sends, family, width, prefix, current_flags, mtu, request_type;
static unsigned fail_socket, up, bad_ack, bad_readback, bad_sender, bad_prefix, timeout, truncated;
static unsigned char expected[16];
static int fake_socket(int domain,int type,int protocol)
{
    ++opens;if(fail_socket)return -1;
    if(domain==AF_INET){assert(type==SOCK_DGRAM && !protocol);return 40;}
    assert(domain==AF_NETLINK && type==SOCK_RAW && protocol==NETLINK_ROUTE);return 41;
}
static int fake_close(int fd){assert(fd==40 || fd==41);++closes;return 0;}
static int fake_ioctl(int fd,unsigned long command,...)
{
    va_list ap;va_start(ap,command);struct ifreq *r=va_arg(ap,struct ifreq *);va_end(ap);
    assert(fd==40 && !strcmp(r->ifr_name,JRN_VIRTUAL));
    switch(command){
    case SIOCGIFFLAGS:r->ifr_flags=current_flags|(up?IFF_UP:0);break;
    case SIOCSIFFLAGS:current_flags=r->ifr_flags&~IFF_POINTOPOINT;break; /* Raw-IP rmnet cannot acquire PTP. */
    case SIOCGIFINDEX:r->ifr_ifindex=99;break;
    case SIOCSIFMTU:mtu=r->ifr_mtu;break;
    case SIOCGIFMTU:r->ifr_mtu=mtu;break;
    default:assert(!"Only link flags/MTU/index are permitted; no legacy routes");
    }
    return 0;
}
static int fake_bind(int fd,const struct sockaddr *a,socklen_t n)
{assert(fd==41 && n==sizeof(struct sockaddr_nl) && a->sa_family==AF_NETLINK);return 0;}
static ssize_t fake_sendto(int fd,const void *p,size_t n,int flags,const struct sockaddr *a,socklen_t length)
{
    const struct nlmsghdr *h=p;
    assert(fd==41 && flags==MSG_DONTWAIT && a->sa_family==AF_NETLINK && length==sizeof(struct sockaddr_nl));
    ++sends;request_type=h->nlmsg_type;assert(h->nlmsg_len==n);
    if(request_type==RTM_NEWADDR){
        const struct ifaddrmsg *v=NLMSG_DATA(h);family=v->ifa_family;width=family==AF_INET?4:16;prefix=v->ifa_prefixlen;
        assert(h->nlmsg_seq==1 && v->ifa_index==99 && prefix==width*8);
        size_t pos=NLMSG_LENGTH(sizeof(*v));unsigned found=0;
        while(pos<n){
            struct rtattr attr;memcpy(&attr,(const unsigned char *)p+pos,sizeof(attr));
            assert(attr.rta_len>=sizeof(attr) && pos+RTA_ALIGN(attr.rta_len)<=n);
            const unsigned char *bytes=(const unsigned char *)p+pos+sizeof(attr);
            if(attr.rta_type==IFA_LOCAL || attr.rta_type==IFA_ADDRESS){
                assert(attr.rta_len==RTA_LENGTH(width) && !memcmp(bytes,expected,width));++found;
            }else{unsigned f;assert(attr.rta_type==8 && attr.rta_len==8);memcpy(&f,bytes,4);assert(f==0x202);}
            pos+=RTA_ALIGN(attr.rta_len);
        }
        assert(found==2 && (current_flags&IFF_NOARP) && !(current_flags&IFF_POINTOPOINT));
    }else assert(request_type==RTM_GETADDR && h->nlmsg_seq==2);
    return n;
}
static int fake_poll(struct pollfd *p,nfds_t count,int ms)
{assert(count==1 && p->fd==41 && ms==2000);p->revents=POLLIN;return timeout?0:1;}
static ssize_t fake_recvmsg(int fd,struct msghdr *msg,int flags)
{
    assert(fd==41 && flags==MSG_DONTWAIT && msg->msg_iovlen==1);
    struct sockaddr_nl *nl=msg->msg_name;memset(nl,0,sizeof(*nl));nl->nl_family=AF_NETLINK;nl->nl_pid=bad_sender;
    msg->msg_flags=truncated?MSG_TRUNC:0;
    unsigned char *out=msg->msg_iov[0].iov_base;
    struct nlmsghdr h={0};h.nlmsg_type=NLMSG_ERROR;
    if(request_type==RTM_NEWADDR){
        struct nlmsgerr e={0};h.nlmsg_seq=bad_ack?7:1;h.nlmsg_len=sizeof(h)+sizeof(e);
        memcpy(out,&h,sizeof(h));memcpy(out+sizeof(h),&e,sizeof(e));return h.nlmsg_len;
    }
    h.nlmsg_seq=2;h.nlmsg_type=RTM_NEWADDR;
    struct ifaddrmsg v={0};v.ifa_family=family;v.ifa_prefixlen=bad_prefix?24:prefix;v.ifa_index=99;
    h.nlmsg_len=NLMSG_LENGTH(sizeof(v))+RTA_SPACE(width);
    memcpy(out,&h,sizeof(h));memcpy(out+sizeof(h),&v,sizeof(v));
    unsigned char address[16];memcpy(address,expected,width);if(bad_readback)address[width-1]^=1;
    size_t used=NLMSG_LENGTH(sizeof(v));used+=attribute(out+used,IFA_ADDRESS,address,width);
    struct nlmsghdr done={0};done.nlmsg_seq=2;done.nlmsg_type=NLMSG_DONE;done.nlmsg_len=sizeof(done);
    memcpy(out+used,&done,sizeof(done));return used+sizeof(done);
}
static void reset(void)
{opens=closes=sends=current_flags=mtu=fail_socket=up=bad_ack=bad_readback=bad_sender=bad_prefix=timeout=truncated=0;}
int main(void)
{
    struct jw_runtime r={0};r.family.known=1;r.family.value=4;r.ipv4.known=r.ipv4.value=1;
    r.mtu.known=1;r.mtu.value=1410;memcpy(r.ipv4_address,(unsigned char[]){10,0,0,2},4);memcpy(expected,r.ipv4_address,4);
    reset();assert(!jd_configure(&r) && sends==2 && opens==closes && mtu==1410 && prefix==32);
    for(unsigned i=0;i<7;++i){
        reset();switch(i){case 0:up=1;break;case 1:bad_ack=1;break;case 2:bad_sender=1;break;
        case 3:bad_readback=1;break;case 4:bad_prefix=1;break;case 5:timeout=1;break;case 6:truncated=1;break;}
        assert(jd_configure(&r) && opens==closes);
    }
    reset();r.ipv4_address[0]=127;assert(jd_configure(&r) && !opens);r.ipv4_address[0]=10;
    reset();r.family.value=6;r.ipv6.known=r.ipv6.value=1;r.ipv6_prefix=64;
    memcpy(r.ipv6_address,(unsigned char[]){0x20,1,0xd,0xb8},4);r.ipv6_address[15]=2;memcpy(expected,r.ipv6_address,16);
    assert(!jd_configure(&r) && prefix==128 && opens==closes); /* Modem /64 is never copied to KitKat. */
    reset();r.mtu.value=1279;assert(jd_configure(&r) && !opens);
    puts("PASS actual native data configuration: raw-IP rmnet NOARP, IPv4 /32 and IPv6 /128, MTU/address readback, strict kernel ACK/source, malformed/truncated/timeout rejection; no real sockets, packets or route messages");
    return 0;
}
