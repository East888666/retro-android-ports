#include "sim.h"
#include "qmi.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct jq_reply response;
static int queries, invalid_transport, expect_session;
static unsigned expected_message;
static void append(struct jq_reply *r, unsigned tag, const unsigned char *p, size_t n)
{
    r->bytes[r->size++] = tag; r->bytes[r->size++] = n; r->bytes[r->size++] = n >> 8;
    memcpy(r->bytes+r->size,p,n);r->size+=n;
}
int jq_query(unsigned service, unsigned message, const unsigned char *data, size_t size, struct jq_reply *out)
{
    static const unsigned char card[] = {0,1,255,255,255,255,255,255,2,
      2,0,0,0,3,0,1,0,0,0,0,1,2,7,2,11,0,0,16,
      0xa0,0,0,0,0x87,0x10,2,0xff,0x86,0xff,0xff,0x89,0xff,0xff,0xff,0xff,
      0,3,3,10,1,3,10};
    assert(service==11 && message==0x2f && !data && !size);
    memset(out,0,sizeof(*out));out->size=7;append(out,0x10,card,sizeof(card));return 0;
}
int jq_query_result(unsigned service,unsigned message,const unsigned char *p,size_t n,struct jq_reply *out)
{
    assert(service==11 && message==expected_message && n>=13 && p[0]==1 && p[1]==2);
    assert(p[3]==expect_session && p[4]==0 && p[5]==2);
    assert(p[11]==0 && p[12]==0x3f);
    ++queries;*out=response;return invalid_transport;
}
static void fresh(unsigned message, int session, const unsigned char *p,size_t n)
{
    static const unsigned char result[]={0,0,0,0},sw[]={0x90,0};
    memset(&response,0,sizeof(response));response.size=7;
    append(&response,2,result,4);append(&response,0x10,sw,2);append(&response,0x11,p,n);
    expected_message=message;expect_session=session;queries=invalid_transport=0;
}
int main(void)
{
    RIL_SIM_IO_v6 in;RIL_SIM_IO_Response out;char text[128],imsi[16];
    unsigned char attributes[26]={9,0,7,0x6f,0};
    unsigned char data[]={9,0,8,0x49,0x06,0x00,0x21,0x43,0x65,0x87,0x09};
    memset(&in,0,sizeof(in));in.command=0xc0;in.fileid=0x6f07;in.path="3F007FFF";in.p3=15;
    fresh(0x24,0,attributes,sizeof(attributes));
    assert(!jr_sim_io(&in,&out,text,sizeof(text)) && out.sw1==0x90 && strlen(text)==30);
    assert(!strncmp(text,"000000096F0704",14));
    in.command=0xb0;in.p3=9;fresh(0x20,0,data,sizeof(data));
    assert(!jr_sim_io(&in,&out,text,sizeof(text)) && strlen(text)==18);
    assert(!jr_imsi(NULL,imsi,sizeof(imsi)) && strlen(imsi)==15);
    data[4]=0xab;fresh(0x20,0,data,sizeof(data));assert(jr_imsi(NULL,imsi,sizeof(imsi)));data[4]=6;
    in.command=0xb2;in.p1=1;in.p2=4;fresh(0x21,0,data,sizeof(data));
    assert(!jr_sim_io(&in,&out,text,sizeof(text)));
    in.p2=2;queries=0;assert(jr_sim_io(&in,&out,text,sizeof(text)) && !queries);
    in.p2=0;in.p1=0;in.command=0xb0;in.fileid=0x2fe2;in.path="3F00";
    fresh(0x20,7,data,sizeof(data));assert(!jr_sim_io(&in,&out,text,sizeof(text)));
    invalid_transport=1;assert(jr_sim_io(&in,&out,text,sizeof(text)));invalid_transport=0;
    for(size_t n=0;n<sizeof(data);++n){fresh(0x20,7,data,n);assert(jr_sim_io(&in,&out,text,sizeof(text)));}
    in.command=0xdc;queries=0;assert(jr_sim_io(&in,&out,text,sizeof(text))==-2 && !queries);
    in.command=0x20;assert(jr_sim_io(&in,&out,text,sizeof(text))==-2 && !queries);
    in.command=0xb0;in.path="3F0Z";assert(jr_sim_io(&in,&out,text,sizeof(text)) && !queries);
    in.path="3F00";in.aidPtr="A000";assert(jr_sim_io(&in,&out,text,sizeof(text)) && !queries);
    puts("PASS read-only UIM: bound slot/session, real file metadata and bytes, legacy KitKat layout, IMSI digit validation, truncation/write/PIN/AID rejection (identifiers withheld)");
    return 0;
}
