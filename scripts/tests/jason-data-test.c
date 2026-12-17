/* Actual single-bearer lifecycle with fake kernel/modem endpoints. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#define JASON_IMS_DONOR
#include "../../devices/jason/kitkat/radio/data.c"

static unsigned step, fail_step, starts, stops, unlocks, downs, releases, port_closes;
static unsigned local_starts, local_stops, local_releases, local_downs, primary_releases, base_opens;
static unsigned modem_status = 2, status_error, stop_error, uncertain_start, uncertain_port;
static unsigned lock_error, configured_family, ipv6_mode;
static unsigned gateway_known = 1;
static unsigned gateway6_known = 1;
static char property[92];
static int stage(void) { return ++step == fail_step ? -1 : 0; }
int property_get(const char *key, char *out, const char *fallback)
{ assert(!strcmp(key,"sys.jason.radio.data")); strcpy(out,*property?property:fallback); return strlen(out); }
int property_set(const char *key, const char *value)
{ assert(!strcmp(key,"sys.jason.radio.data")); strcpy(property,value); return 0; }
int jd_lock(void) { return lock_error ? -1 : 42; }
int jd_idle(void) { return stage(); }
void jd_unlock(int fd) { assert(fd==42); ++unlocks; }
void jd_log(const char *f, ...) { (void)f; }
int jrn_open(struct jrn_state *r) { memset(r,0,sizeof(*r)); r->fd=43; return stage(); }
void jrn_close(struct jrn_state *r) { assert(r->fd==43); r->fd=-1; }
int jrn_prepare(struct jrn_state *r)
{ int rc=stage(); r->associated=r->vnd=r->physical_ep=r->virtual_ep=1; return rc; }
int jrn_prepare_local(struct jrn_state *r, const struct jrn_state *base)
{ assert(base->associated && base->vnd); r->link_local=r->vnd=r->physical_ep=r->virtual_ep=1; return stage(); }
int jrn_release_vnd(struct jrn_state *r)
{ assert(r->associated && !r->link_local); ++primary_releases; r->vnd=r->physical_ep=r->virtual_ep=0; return 0; }
int jrn_prepare_primary(struct jrn_state *r)
{ assert(r->associated && !r->vnd); r->vnd=r->physical_ep=r->virtual_ep=1; return stage(); }
int jrn_release(struct jrn_state *r)
{
    if (r->link_local) ++local_releases; else ++releases;
    assert(r->fd==43); r->associated=r->vnd=r->physical_ep=r->virtual_ep=0;
    return 0;
}
int jdp_open(struct jdp_port *p, struct jw_error *e)
{
    (void)e; ++base_opens; memset(p,0,sizeof(*p)); p->link.fd=44; p->endpoint=1;
    p->owned=1; p->uncertain=uncertain_port; return uncertain_port ? -1 : stage();
}
int jdp_qmap(struct jdp_port *p, struct jw_error *e)
{ (void)e; assert(p->owned); p->restore_format=1; return stage(); }
int jdp_close(struct jdp_port *p, struct jw_error *e)
{ (void)e; assert(!p->uncertain); if(p->owned)++port_closes; p->owned=0;p->link.fd=-1;return 0; }
int jip_initialize(const struct jrn_state *r, const struct jdp_port *p)
{ assert(r->vnd && p->owned && p->restore_format); return stage(); }
int jw_start_apn(struct jw_session *s, const char *apn, unsigned family,
                 unsigned endpoint, unsigned mux, struct jw_error *e)
{
    (void)e; ++starts; assert(endpoint==1 && mux==1 && family==(ipv6_mode?6u:4u));
    assert(!strcmp(apn,ipv6_mode?"ims":"cmnet"));
    s->family=family; s->link.fd=45;
    if(uncertain_start){s->uncertain=1;return -1;}
    if(stage())return -1;
    s->handle=0x1234;return 0;
}
int jw_start_modem_link_local(struct jw_session *s, unsigned endpoint,
                              unsigned mux, struct jw_error *e)
{
    (void)e; assert(endpoint==1 && mux==2); ++local_starts;
    s->family=6; s->link.fd=46;
    if(uncertain_start){s->uncertain=1;return -1;}
    if(stage())return -1;
    s->handle=0x8888;return 0;
}
int jrn_bind_ipv6(const struct jrn_state *s, const struct jw_runtime *r)
{ assert(s->link_local && r->ipv6_address[0]==0xfe); return stage(); }
int jip_register_local(const struct jrn_state *r)
{ assert(r->link_local && r->vnd); return stage(); }
int jw_read_runtime(struct jw_session *s, struct jw_runtime *r, struct jw_error *e)
{
    (void)e; assert(s->handle); memset(r,0,sizeof(*r));
    r->family.known=1;r->family.value=s->family;r->mtu.known=1;r->mtu.value=1410;
    if(s->family==4) {
        r->ipv4.known=r->ipv4.value=1;
        memcpy(r->ipv4_address,(unsigned char[]){10,0,0,2},4);
        if(gateway_known) {
            r->gateway4.known=r->gateway4.value=1;
            memcpy(r->gateway4_address,(unsigned char[]){10,0,0,1},4);
        }
        r->dns4_count.known=r->dns4_count.value=1;
        memcpy(r->dns4_address[0],(unsigned char[]){192,0,2,53},4);
    } else if (s->handle==0x8888) {
        r->ipv6.known=r->ipv6.value=1;
        r->ipv6_address[0]=0xfe;r->ipv6_address[1]=0x80;
        r->ipv6_address[15]=2;r->ipv6_prefix=64;r->mtu.value=2000;
    } else {
        r->ipv6.known=r->ipv6.value=1;
        memcpy(r->ipv6_address,(unsigned char[]){0x20,1,0xd,0xb8},4);
        r->ipv6_address[15]=2;r->ipv6_prefix=64;
        if(gateway6_known) {
            r->gateway6.known=r->gateway6.value=1;
            memcpy(r->gateway6_address,(unsigned char[]){0xfe,0x80},2);
            r->gateway6_address[15]=1;r->gateway6_prefix=64;
        }
    }
    return stage();
}
int jd_configure(const struct jw_runtime *r)
{ configured_family=r->family.value; return stage(); }
int jip_set_up(const char *ifname, int up)
{
    if (up) return stage();
    if (!strcmp(ifname, JRN_LOCAL_VIRTUAL)) ++local_downs;
    else if (!strcmp(ifname, JRN_VIRTUAL)) ++downs;
    else assert(!strcmp(ifname,JRN_PHYSICAL));
    return 0;
}
int jw_status(struct jw_session *s, unsigned *status, struct jw_error *e)
{ (void)e; assert(s->handle && !s->uncertain); *status=modem_status; return status_error ? -1 : stage(); }
int jw_stop(struct jw_session *s, struct jw_error *e)
{
    (void)e;
    if(s->handle){if(s->handle==0x8888)++local_stops;else ++stops;if(stop_error){s->uncertain=1;return -1;}s->handle=0;}
    s->link.fd=-1;return 0;
}
static void reset(void)
{
    memset(&owner,0,sizeof(owner)); memset(property,0,sizeof(property));
    step=fail_step=starts=stops=unlocks=downs=releases=port_closes=0;
    local_starts=local_stops=local_releases=local_downs=primary_releases=base_opens=0;
    modem_status=2;status_error=stop_error=uncertain_start=uncertain_port=lock_error=ipv6_mode=0;gateway_known=gateway6_known=1;
    failure=PDP_FAIL_ERROR_UNSPECIFIED;
}
static int setup_call(struct jd_call *out)
{
    const char *p[]={"16",ipv6_mode?"2":"0",ipv6_mode?"ims":"cmnet",NULL,NULL,"0",
                     ipv6_mode==2?"IPV4V6":ipv6_mode?"IPV6":"IP"};
    return jd_setup(p,sizeof(p),out);
}
int main(void)
{
    struct jd_call call; size_t count;
    const char *down[]={"1","0"};
    reset();assert(jd_setup(NULL,0,&call) && !step);
    const char *bad[]={"16","0","cmnet",NULL,NULL,"0","IPV4V6"};
    assert(!jd_setup(bad,sizeof(bad),&call) && call.ril.status==PDP_FAIL_SERVICE_OPTION_NOT_SUPPORTED && !starts);
    bad[1]="2";bad[6]="IP";
    assert(!jd_setup(bad,sizeof(bad),&call) && call.ril.status==PDP_FAIL_SERVICE_OPTION_NOT_SUPPORTED && !starts);
    bad[1]="0";bad[2]="ims";bad[6]="IPV6";
    assert(!jd_setup(bad,sizeof(bad),&call) && call.ril.status==PDP_FAIL_SERVICE_OPTION_NOT_SUPPORTED && !starts);
    bad[1]="2";
    reset();ipv6_mode=1;assert(!jd_setup(bad,sizeof(bad),&call) && !call.ril.status && configured_family==6);
    assert(!jd_shutdown());
    reset();
    bad[1]="0";bad[2]="cmnet";
    bad[6]="IP";bad[0]="4294967296";assert(jd_setup(bad,sizeof(bad),&call) && !starts);bad[0]="16";
    bad[3]="credential";assert(!jd_setup(bad,sizeof(bad),&call) && call.ril.status && !starts);
    reset();assert(!setup_call(&call) && !call.ril.status && call.ril.cid==1 && call.ril.active==2);
    assert(configured_family==4 && !strcmp(call.ril.type,"IP") && !strcmp(call.ril.ifname,JRN_VIRTUAL));
    assert(!strcmp(call.ril.addresses,"10.0.0.2/32") && !strcmp(call.ril.dnses,"192.0.2.53") && !strcmp(call.ril.gateways,"10.0.0.1"));
    assert(call.ril.addresses==call.addresses && !strcmp(property,"owned"));
    assert(!setup_call(&call) && starts==1); /* Idempotence uses actual status. */
    assert(!jd_list(&call,&count) && count==1 && call.ril.active==2);
    reset(); ipv6_mode=1; assert(!setup_call(&call) && !call.ril.status);
    assert(!jd_dcm_setup(2,1,&call) && !call.ril.status && starts==1);
    assert(owner.framework_lease && owner.dcm_lease);
    assert(!jd_dcm_deactivate(1) && owner.framework_lease && !owner.dcm_lease);
    assert(!stops && !releases && !strcmp(property,"owned"));
    assert(!jd_dcm_cleanup() && !stops && owner.framework_lease);
    assert(!jd_dcm_setup(2,1,&call) && !call.ril.status);
    assert(!jd_dcm_cleanup() && !owner.dcm_lease && owner.framework_lease && !stops);
    assert(!jd_deactivate(down,sizeof(down)) && stops==1 && releases==1);
    reset(); ipv6_mode=1; assert(!jd_dcm_setup(2,1,&call) && !call.ril.status);
    assert(jd_dcm_deactivate(1) == 0 && stops==1);
    assert(jd_dcm_deactivate(1) != 0 && stops==1);
    assert(!jd_dcm_cleanup() && stops==1);
    reset(); ipv6_mode=1; assert(!jd_dcm_setup(2,1,&call) && !call.ril.status);
    assert(!jd_dcm_cleanup() && stops==1 && !owner.dcm_lease);
    assert(!jd_dcm_cleanup() && stops==1);
    reset(); assert(!setup_call(&call) && !call.ril.status);
    assert(jd_dcm_deactivate(1) != 0 && owner.framework_lease && stops==0);
    ipv6_mode=1;assert(!setup_call(&call) && call.ril.status==PDP_FAIL_ONLY_SINGLE_BEARER_ALLOWED && starts==1);ipv6_mode=0;
    status_error=1;assert(jd_list(&call,&count) && count==0);status_error=0;
    modem_status=3;assert(jd_poll(&call,&count)==1 && count==1 && call.ril.active==1);
    assert(jd_poll(&call,&count)==0);modem_status=2;
    assert(jd_poll(&call,&count)==1 && call.ril.active==2);
    assert(!jd_deactivate(down,sizeof(down)) && stops==1 && releases==1 && downs==1 && port_closes==1 && unlocks==1 && !*property);
    assert(!jd_list(&call,&count) && !count);
    reset();gateway_known=0;assert(!setup_call(&call) && !call.ril.status && !*call.ril.gateways);
    assert(!jd_shutdown()); /* Unknown gateway stays absent; never invent a route. */
    reset();ipv6_mode=1;assert(!setup_call(&call) && configured_family==6);
    assert(!strcmp(call.ril.addresses,"2001:db8::2/128") && !strcmp(call.ril.type,"IPV6") &&
           !strcmp(call.ril.gateways,"fe80::1"));
    assert(!jd_shutdown() && stops==1 && unlocks==1);
    reset();ipv6_mode=1;gateway6_known=0;assert(!setup_call(&call) && !*call.ril.gateways);
    assert(!jd_shutdown());
    reset();ipv6_mode=2;assert(!setup_call(&call) && configured_family==6 && !strcmp(call.ril.type,"IPV6"));
    assert(!jd_shutdown());
    reset();assert(!setup_call(&call));modem_status=1;
    assert(jd_poll(&call,&count)==1 && count==0);
    assert(!stops && releases==1 && port_closes==1 && !*property);
    assert(!setup_call(&call) && call.ril.status==PDP_FAIL_ONLY_SINGLE_BEARER_ALLOWED && starts==1);
    assert(!jd_deactivate(down,sizeof(down)) && !jd_list(&call,&count) && !count);
    /* Every stage fails once; known ownership unwinds, no packet probes. */
    for(unsigned i=1;i<=12;++i) {
        reset();fail_step=i;assert(!setup_call(&call) && call.ril.status && !owner.active);
        assert(!owner.blocked && unlocks==1 && !*property);
    }
    reset();lock_error=1;assert(!setup_call(&call) && call.ril.status==PDP_FAIL_INSUFFICIENT_RESOURCES && !step);
    reset();uncertain_start=1;assert(!setup_call(&call) && call.ril.status && owner.blocked);
    assert(!stops && !releases && !port_closes && !unlocks && !strcmp(property,"uncertain"));
    assert(!setup_call(&call) && starts==1 && call.ril.suggestedRetryTime==INT_MAX);
    assert(jd_list(&call,&count) && jd_deactivate(down,sizeof(down)) && !stops);
    reset();uncertain_port=1;assert(!setup_call(&call) && owner.blocked && !starts && !port_closes);
    reset();assert(!setup_call(&call));stop_error=1;assert(jd_deactivate(down,sizeof(down)) && stops==1);
    assert(jd_shutdown() && stops==1 && !downs && !releases && !port_closes && !unlocks);
    /* Crash marker is checked on process initialization, before reporting idle. */
    reset();strcpy(property,"owned");assert(jd_list(&call,&count) && !count);
    assert(!setup_call(&call) && !starts && call.ril.status);
    /* Two independent WDS clients, one port. DPL must never be listed as CID1. */
    struct jd_modem_link local;
    reset();assert(!jd_datad_acquire(&local));
    assert(!strcmp(local.ifname,JRN_LOCAL_VIRTUAL) && local.ipv6[0]==0xfe && local.ipv6[15]==2);
    assert(!jd_list(&call,&count) && !count && base_opens==1 && local_starts==1);
    assert(!jd_datad_acquire(&local) && local_starts==1);
    assert(!setup_call(&call) && !call.ril.status && base_opens==1);
    assert(!jd_datad_release() && !local_stops);
    assert(!jd_datad_release() && local_stops==1 && local_releases==1 && local_downs==1);
    assert(!stops && !port_closes && !jd_list(&call,&count) && count==1);
    assert(!jd_deactivate(down,sizeof(down)) && port_closes==1 && unlocks==1);
    reset();assert(!setup_call(&call) && !jd_datad_acquire(&local));
    assert(!jd_deactivate(down,sizeof(down)) && stops==1 && primary_releases==1);
    assert(!local_stops && !local_releases && !port_closes);
    assert(!setup_call(&call) && !call.ril.status && base_opens==1 && starts==2);
    assert(!jd_deactivate(down,sizeof(down)) && !port_closes);
    assert(!jd_datad_release() && local_stops==1 && port_closes==1 && unlocks==1);
    reset();assert(!setup_call(&call));fail_step=step+5; /* local WDS runtime */
    assert(jd_datad_acquire(&local) && local_stops==1 && local_releases==1);
    assert(!stops && !port_closes && !jd_list(&call,&count) && count==1);
    assert(!jd_deactivate(down,sizeof(down)) && port_closes==1);
    puts("PASS actual RIL data owner: cmnet IPv4/IMS IPv6, one APN plus local mux2, independent lease release/restart, live list/suspend/drop, ordered own-only teardown, every setup-stage failure, uncertain START/STOP/DPM lockout and crash marker; no real RF/packets");
    return 0;
}
