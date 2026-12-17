/* Actual SMS codec/queue/ACK logic; every modem operation is a local fixture. */
#include <assert.h>
#include "../../devices/jason/kitkat/radio/sms.c"
static unsigned sent, acks, deliveries, raw_reads, subscriptions, bindings, primaries, marks, scans;
static int fail_send, expect_ims, fail_mark, malformed_list;
static const char *expected_pdu = "0004";
static int expected_unsol = RIL_UNSOL_RESPONSE_NEW_SMS;
static void append(struct jq_reply *r,unsigned tag,const unsigned char *p,size_t n)
{
 r->bytes[r->size++]=tag;r->bytes[r->size++]=n;r->bytes[r->size++]=n>>8;
 memcpy(r->bytes+r->size,p,n);r->size+=n;r->bytes[5]=(r->size-7)&255;r->bytes[6]=(r->size-7)>>8;
}
int jq_link_open(unsigned service,struct jq_link *c)
{assert(service==5);c->fd=123;c->service=5;return 0;}
void jq_link_close(struct jq_link *c){c->fd=-1;}
int jq_link_poll(struct jq_link *c,jq_indication_fn cb,void *p)
{(void)c;(void)cb;(void)p;return 0;}
int jq_link_exchange(struct jq_link *c,unsigned message,const unsigned char *p,size_t n,
 struct jq_reply *r,jq_indication_fn cb,void *opaque)
{
 static const unsigned char ok[]={0,0,0,0},ref[]={23,0},read[]={1,6,2,0,0,4};
 (void)cb;(void)opaque;assert(c->fd==123);memset(r,0,sizeof(*r));r->size=7;
 append(r,2,ok,sizeof(ok));
 if(message==1){assert(n==4&&p[0]==0x10&&p[3]==1);++subscriptions;}
 else if(message==0x4c){assert(n==4&&p[0]==1&&p[3]==0);++bindings;}
 else if(message==0x45){assert(n==4&&p[0]==1&&p[3]==1);++primaries;}
 else if(message==0x20){++sent;assert(n==9&&p[0]==1&&p[3]==6&&p[4]==3&&p[6]==0&&p[7]==1);if(fail_send)return -1;append(r,1,ref,2);}
 else if(message==0x37){++acks;assert(n==(expect_ims?13u:9u)&&p[3]==1&&p[4]==2&&p[5]==3&&p[6]==4&&p[7]==1&&p[8]==1);if(expect_ims)assert(p[9]==0x12&&p[12]==1);}
 else if(message==0x22){++raw_reads;assert(n==12&&p[3]==1&&p[4]==7&&p[11]==1);append(r,1,read,sizeof(read));}
 else if(message==0x23){++marks;assert(n==13&&p[0]==1&&p[1]==6&&p[3]==1&&p[4]==7&&p[8]==0&&p[9]==0x10&&p[12]==1);if(fail_mark)return -1;}
 else if(message==0x3b){assert(n==4&&p[0]==1&&p[1]==1&&p[2]==0&&p[3]<=1);}
 else if(message==0x31){
  static const unsigned char list[]={1,0,0,0,7,0,0,0,1},empty[]={0,0,0,0};
  ++scans;assert(n==12&&p[0]==1&&p[3]<=1&&p[4]==0x10&&p[7]==1&&p[8]==0x11&&p[11]==1);
  append(r,1,p[3]?list:empty,p[3]?sizeof(list)-(malformed_list?1:0):sizeof(empty));
 }
 else assert(0);
 return 0;
}
static void deliver(int code, const void *p, size_t n)
{
    assert(code == expected_unsol && n == strlen(expected_pdu) && !strcmp(p, expected_pdu));
    ++deliveries;
}
static void event(int stored,int ims)
{
 struct jq_reply r={{4,0,0,1,0,0,0},7};
 unsigned char transfer[]={0,1,2,3,4,6,2,0,0,4},storage[]={1,7,0,0,0},yes[]={1};
 append(&r,stored?0x10:0x11,stored?storage:transfer,stored?sizeof(storage):sizeof(transfer));
 if(ims)append(&r,0x16,yes,1);
 assert(!jq_validate_indication(r.bytes,r.size));indication(&r,NULL);
}
int main(void)
{
 static const struct RIL_Env environment={NULL,deliver,NULL};
 const char *args[]={NULL,"0100"},*bad[]={"0Z","0100"};RIL_SMS_Response out;int ack[]={1,0};
 env=&environment;
 assert(!jr_sms_send(args,sizeof(args),&out)&&out.messageRef==23&&sent==1&&subscriptions==1);
 assert(bindings==1&&primaries==1);
 fail_send=1;assert(jr_sms_send(args,sizeof(args),&out)&&sent==2);fail_send=0;
 assert(jr_sms_send(bad,sizeof(bad),&out)&&sent==2);
 assert(jr_sms_send(args,sizeof(args)-1,&out)&&sent==2);
 event(0,0);assert(count==1);dispatch();assert(deliveries==1&&awaiting_ack);
 event(0,0);dispatch();assert(deliveries==1&&count==1);
 assert(!jr_sms_ack(ack,sizeof(ack))&&acks==1&&!awaiting_ack);
 count=0;assert(jr_sms_ack(ack,sizeof(ack))&&acks==1);
 expect_ims=1;event(0,1);dispatch();assert(!jr_sms_ack(ack,sizeof(ack))&&acks==2);
 expect_ims=0;event(1,0);dispatch();assert(raw_reads==1&&awaiting_ack);
 assert(!jr_sms_ack(ack,sizeof(ack))&&acks==2&&marks==1);
 rescan();assert(scans==2&&count==1);
 rescan();assert(scans==4&&count==1); /* Index deduplication before delivery. */
 dispatch();assert(awaiting_ack&&deliveries==4);
 rescan();assert(count==0); /* Pending delivery is not queued twice. */
 assert(!jr_sms_ack(ack,sizeof(ack))&&marks==2);
 { int no[]={0,211}; event(1,0);dispatch();assert(!jr_sms_ack(no,sizeof(no))&&marks==2&&!awaiting_ack); }
 malformed_list=1;rescan();assert(!count);malformed_list=0;
 event(1,0);event(1,0);assert(count==1);dispatch();fail_mark=1;
 assert(!jr_sms_ack(ack,sizeof(ack))&&marks==3&&pending_mark&&!awaiting_ack);
 rescan();assert(!count); /* Accepted message is not dispatched during tag retries. */
 fail_mark=0;mark_read();assert(!pending_mark&&marks==4);
 {int memory=0;assert(!jr_sms_memory(&memory,sizeof(memory)));memory=1;assert(!jr_sms_memory(&memory,sizeof(memory)));
  memory=2;assert(jr_sms_memory(&memory,sizeof(memory)));assert(jr_sms_memory(NULL,0));}
 {struct jq_reply r={{4,0,0,1,0,0,0},7};unsigned char malformed[]={0,1,2,3,4,6,8,0,0,4};
  append(&r,0x11,malformed,sizeof(malformed));indication(&r,NULL);assert(!count);}
 /* Jason emits the 3GPP TPDU in 0x11 and its SMSC prefix in 0x15.
  * 0x24 is the observed SMS-DELIVER first octet, not an SMSC length. */
 {
    static const unsigned char smsc[] = {3, 0x91, 0x21, 0x43};
    static const unsigned char malformed_smsc[] = {4, 0x91, 0x21, 0x43};
    unsigned char transfer[] = {0, 1, 2, 3, 4, 6, 2, 0, 0x24, 0};
    struct jq_reply r = {{4, 0, 0, 1, 0, 0, 0}, 7};
    unsigned delivered_before = deliveries;
    unsigned acked_before = acks;
    append(&r, 0x11, transfer, sizeof(transfer));
    append(&r, 0x15, malformed_smsc, sizeof(malformed_smsc));
    indication(&r, NULL);
    assert(!count);
    r.size = 7;
    append(&r, 0x11, transfer, sizeof(transfer));
    append(&r, 0x15, smsc, sizeof(smsc));
    expected_pdu = "039121432400";
    indication(&r, NULL);
    dispatch();
    assert(deliveries == delivered_before + 1 && awaiting_ack);
    assert(!jr_sms_ack(ack, sizeof(ack)) && acks == acked_before + 1);
    r.size = 7;
    transfer[8] = 0x02;
    append(&r, 0x11, transfer, sizeof(transfer));
    append(&r, 0x15, smsc, sizeof(smsc));
    expected_pdu = "039121430200";
    expected_unsol = RIL_UNSOL_RESPONSE_NEW_SMS_STATUS_REPORT;
    indication(&r, NULL);
    dispatch();
    assert(deliveries == delivered_before + 2 && awaiting_ack);
    assert(!jr_sms_ack(ack, sizeof(ack)) && acks == acked_before + 2);
 }
 for(unsigned i=0;i<SMS_QUEUE+5;++i)event(0,0);
 assert(count==SMS_QUEUE);head=count=0;
 puts("PASS actual 3GPP SMS: primary binding, bounded PDU/queue, no send retries, transfer/stored delivery, separate SMSC prefix, unread rescan/deduplication, positive-ACK-only read tags and IMS context; endpoints mocked, no SMS sent");
 return 0;
}
