/* Execute the actual IPA boot-lifetime guard and ioctl sequence with mocks. */
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <unistd.h>
static unsigned hw, bitmap, calls, fail_command, socket_failure, property_failure;
static char state[92];
static FILE *mock_fopen(const char *, const char *);
static int mock_socket(int, int, int);
static int mock_ioctl(int, unsigned long, ...);
static int mock_close(int);
#define fopen mock_fopen
#define socket mock_socket
#define ioctl mock_ioctl
#define close mock_close
#include "../../devices/jason/kitkat/radio/ims_ipa.c"
#undef fopen
#undef socket
#undef ioctl
#undef close
void jrn_put32(unsigned char *p, uint32_t v)
{ for(unsigned i=0;i<4;++i)p[i]=v>>(i*8); }
int property_get(const char *name, char *value, const char *fallback)
{ assert(!strcmp(name,"sys.jason.ims.ipa"));strcpy(value,*state?state:fallback);return strlen(value); }
int property_set(const char *name, const char *value)
{ assert(!strcmp(name,"sys.jason.ims.ipa"));if(property_failure)return -1;strcpy(state,value);return 0; }
static FILE *mock_fopen(const char *path, const char *mode)
{
    assert(!strcmp(mode,"r")); FILE *f=tmpfile();assert(f);
    if(!strcmp(path,"/sys/kernel/debug/ipa/hw_type"))fprintf(f,"%u\n",hw);
    else {assert(!strcmp(path,"/sys/kernel/debug/ipa/stats"));fprintf(f,"con_clnt_bmap=0x%x\n",bitmap);}
    rewind(f);return f;
}
static int mock_socket(int family,int type,int protocol)
{ assert(family==AF_INET && type==SOCK_DGRAM && !protocol);return socket_failure?-1:40; }
static int mock_close(int fd) { assert(fd==40);return 0; }
static int mock_ioctl(int fd,unsigned long command,...)
{
    va_list ap;va_start(ap,command);struct ifreq *req=va_arg(ap,struct ifreq *);va_end(ap);
    assert(fd==40 && command==0x89fd && !strcmp(req->ifr_name,JRN_PHYSICAL));
    struct ipa_ioctl *arg=(void *)req->ifr_data;
    assert(arg->command==5+calls && !strcmp(state,"initializing-v1"));++calls;
    assert(arg->value[0]==(arg->command==5?1:10));
    if(arg->command==5)assert(!strcmp((char *)arg->value+4,JRN_VIRTUAL));
    if(arg->command==fail_command)return -1;
    if(arg->command==7)bitmap|=0x20;
    return 0;
}
static void reset(void)
{ hw=6;bitmap=0x7801c;calls=fail_command=socket_failure=property_failure=0;*state=0; }
int main(void)
{
    struct jrn_state s={.associated=1,.vnd=1,.physical_ep=1,.virtual_ep=1};
    struct jdp_port p={.owned=1,.endpoint=1,.consumer=4,.producer=5};
    reset();assert(!jip_initialize(&s,&p) && calls==3 && !strcmp(state,"ready-v1"));
    assert(!jip_initialize(&s,&p) && calls==3); /* reuse never repeats ioctls */
    bitmap&=~0x20;assert(jip_initialize(&s,&p) && calls==3);
    for(unsigned step=5;step<=7;++step) {
        reset();fail_command=step;assert(jip_initialize(&s,&p));
        assert(calls==step-4 && !strcmp(state,"failed-v1"));
        unsigned previous=calls;assert(jip_initialize(&s,&p) && calls==previous);
    }
    reset();socket_failure=1;assert(jip_initialize(&s,&p) && !calls && !strcmp(state,"failed-v1"));
    reset();property_failure=1;assert(jip_initialize(&s,&p) && !calls);
    reset();hw=3;assert(jip_initialize(&s,&p) && !calls && !*state);
    reset();bitmap|=0x20;assert(jip_initialize(&s,&p) && !calls && !*state);
    reset();strcpy(state,"initializing-v1");assert(jip_initialize(&s,&p) && !calls);
    reset();s.uncertain=1;assert(jip_initialize(&s,&p) && !calls);
    puts("PASS actual IPA v2.6L ownership/reuse, ioctl ordering, partial failures and no blind retry");
    return 0;
}
