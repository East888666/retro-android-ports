/* Exercise actual DPM lease and kernel GET allowlist without a device. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <net/if.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <unistd.h>
static int mock_socket(int domain, int type, int protocol);
static int mock_ioctl(int fd, unsigned long request, ...);
static int mock_close(int fd);
#define socket mock_socket
#define ioctl mock_ioctl
#define close mock_close
#include "../../devices/jason/kitkat/radio/data_port.c"
#undef socket
#undef ioctl
#undef close
static unsigned opened, closed, port_opens, port_closes, hw_open, if_up;
static unsigned no_shim, omit_shim, fail_service, fail_message, transport_failure, malformed;
static unsigned post_wda_failure, bad_endpoint, bad_pipes, socket_failure;
static unsigned protocol, format_sets;
static int mock_socket(int domain, int type, int protocol)
{ assert(domain==AF_INET && type==SOCK_DGRAM && !protocol); return socket_failure ? -1 : 40; }
static int mock_close(int fd) { assert(fd==40); return 0; }
static int mock_ioctl(int fd, unsigned long request, ...)
{
    struct ifreq *req;
    va_list ap; va_start(ap,request);req=va_arg(ap,struct ifreq *);va_end(ap);
    assert(fd==40 && !strcmp(req->ifr_name,"rmnet_ipa0"));
    if(request==SIOCGIFFLAGS) {req->ifr_flags=if_up?IFF_UP:0;return 0;}
    assert(request==RMNET_EXTENDED);
    struct rmnet_extended *ex=(void *)req->ifr_data;
    switch(ex->command) {
    case RMNET_GET_EPID:ex->u.values[0]=bad_endpoint?0:1;break;
    case RMNET_GET_EP_PAIR:ex->u.values[0]=4;ex->u.values[1]=bad_pipes?40:5;break;
    default:assert(!"Only GET_EPID3/GET_EP_PAIR16 are allowed; never scan ioctl numbers");
    }
    return 0;
}
int jq_link_open(unsigned service, struct jq_link *link)
{
    assert(service==0x1a || service==0x2f);
    link->fd=100 + ++opened;link->service=service;return 0;
}
void jq_link_close(struct jq_link *link) {if(link->fd>=0)++closed;link->fd=-1;}
static void tlv(struct jq_reply *r,unsigned tag,const unsigned char *p,size_t n)
{
    assert(r->size+n+3<=sizeof(r->bytes));r->bytes[r->size++]=tag;
    r->bytes[r->size++]=n;r->bytes[r->size++]=0;memcpy(r->bytes+r->size,p,n);r->size+=n;
}
int jq_link_exchange(struct jq_link *link,unsigned message,const unsigned char *data,size_t size,
                     struct jq_reply *r,jq_indication_fn cb,void *arg)
{
    unsigned char result[]={0,0,0,0};
    int failure=link->service==fail_service && message==fail_message;
    memset(r,0,sizeof(*r));r->size=7;assert(!cb && !arg && link->fd>=101);
    if(failure && transport_failure)return -1;
    if(failure){result[0]=1;result[2]=26;}
    if(link->service==0x1a && (!hw_open || post_wda_failure)){result[0]=1;result[2]=48;}
    tlv(r,2,result,4);
    if(link->service==0x1a) {
        if (message == 0x20) {
            assert(hw_open && size == 50 && data[0] == 0x10 && data[3] == 0);
            assert(data[4]==0x11 && u32(data+7)==2 && data[11]==0x12 && data[18]==0x13 &&
                   data[39]==0x17 && u32(data+42)==4 && u32(data+46)==1);
            assert(u32(data+14)==u32(data+21) && (u32(data+14)==0 || u32(data+14)==5));
            if (!failure) protocol=u32(data+14);
            ++format_sets; return 0;
        }
        const unsigned char expected[]={0x10,8,0,4,0,0,0,1,0,0,0};
        const unsigned char raw[]={2,0,0,0},zero[]={protocol,0,0,0};
        assert(message==0x21 && size==sizeof(expected) && !memcmp(data,expected,size));
        if(hw_open){tlv(r,0x11,raw,malformed?3:4);tlv(r,0x12,zero,4);tlv(r,0x13,zero,4);}
        return 0;
    }
    if(message==0x22) {
        unsigned char shim=no_shim?0:1;assert(!data && !size);
        if(!omit_shim)tlv(r,0x10,&shim,1);
    } else if(message==0x20) {
        const unsigned char expected[]={0x11,17,0,1,4,0,0,0,1,0,0,0,4,0,0,0,5,0,0,0};
        assert(size==sizeof(expected) && !memcmp(data,expected,size));++port_opens;
        if(!failure)hw_open=1;
    } else {
        const unsigned char expected[]={0x11,9,0,1,4,0,0,0,1,0,0,0};
        assert(message==0x21 && size==sizeof(expected) && !memcmp(data,expected,size));++port_closes;
        if(!failure)hw_open=0;
    }
    return 0;
}
int main(void)
{
    struct jdp_port p;struct jw_error e;unsigned count;
    assert(!jdp_open(&p,&e) && p.owned && p.endpoint==1 && p.consumer==4 && p.producer==5 &&
           p.raw_ip.known && p.raw_ip.value==2 && p.ul_aggregation.known && !p.ul_aggregation.value);
    assert(!jdp_close(&p,&e) && !p.owned && !hw_open && port_closes==1);
    assert(!jdp_close(&p,&e) && port_closes==1);
    count=port_opens;hw_open=1;assert(jdp_open(&p,&e) && port_opens==count && hw_open);hw_open=0;
    if_up=1;assert(jdp_open(&p,&e) && port_opens==count);if_up=0;
    bad_endpoint=1;assert(jdp_open(&p,&e));bad_endpoint=0;
    bad_pipes=1;assert(jdp_open(&p,&e));bad_pipes=0;
    socket_failure=1;assert(jdp_open(&p,&e));socket_failure=0;
    no_shim=1;assert(jdp_open(&p,&e) && port_opens==count);no_shim=0;
    omit_shim=1;assert(jdp_open(&p,&e) && port_opens==count);omit_shim=0;
    fail_service=0x2f;fail_message=0x22;assert(jdp_open(&p,&e) && !hw_open);
    transport_failure=1;assert(jdp_open(&p,&e));transport_failure=0;
    fail_message=0x20;assert(jdp_open(&p,&e) && !hw_open && !p.owned);
    fail_service=0;post_wda_failure=1;count=port_closes;
    assert(jdp_open(&p,&e) && !hw_open && port_closes==count+1);post_wda_failure=0;
    malformed=1;assert(jdp_open(&p,&e) && !hw_open && !p.owned);malformed=0;
    assert(!jdp_open(&p,&e)); assert(!jdp_qmap(&p,&e) && protocol==5 && p.restore_format);
    assert(jdp_qmap(&p,&e)); assert(!jdp_close(&p,&e) && !protocol && format_sets==2);
    assert(!jdp_open(&p,&e)); fail_service=0x1a; fail_message=0x20;
    assert(jdp_qmap(&p,&e) && p.restore_format); fail_service=0;
    assert(!jdp_close(&p,&e) && !protocol && !p.restore_format);
    assert(!jdp_open(&p,&e)); assert(!jdp_qmap(&p,&e));
    fail_service=0x1a;fail_message=0x20;
    assert(jdp_close(&p,&e) && !p.owned && p.restore_format && e.message==0x20 && e.code==26);
    fail_service=0;protocol=0;
    assert(!jdp_open(&p,&e));fail_service=0x2f;fail_message=0x21;
    assert(jdp_close(&p,&e) && e.code==26 && p.owned && p.link.fd==-1);
    assert(jdp_close(&p,&e)); /* failed/unknown cleanup must not become false success */
    assert(opened==closed);
    puts("PASS actual DPM lease: only kernel GET3/GET16, idle/already-owned guards, exact endpoint/pipes, scoped cleanup; explicit QMAP negotiation/readback/restore/error handling, no real modem/ioctl write");
    return 0;
}
