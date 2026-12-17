/* Actual persistent-client implementation; all endpoints are fixtures. */
#include <assert.h>
#include <string.h>
#include "../../devices/jason/kitkat/radio/voice.c"
static unsigned opens, closes, binds, subscriptions, commands, polls;
static int open_error, bind_error, subscribe_error, command_error, poll_error, transport_error;
int jq_link_open(unsigned service, struct jq_link *link)
{ assert(service == 9); ++opens; if (open_error) return -1; link->fd = 99; return 0; }
void jq_link_close(struct jq_link *link) { if (link->fd >= 0) ++closes; link->fd = -1; }
int jq_link_poll(struct jq_link *link, jq_indication_fn cb, void *opaque)
{ assert(link->fd == 99 && cb); (void)opaque; ++polls; return poll_error; }
int jq_link_exchange(struct jq_link *link, unsigned message, const unsigned char *data, size_t size,
                     struct jq_reply *reply, jq_indication_fn cb, void *opaque)
{
    int fail = 0;
    assert(link->fd == 99 && cb); (void)opaque;
    memset(reply, 0, sizeof(*reply)); reply->size = 14;
    reply->bytes[7] = 2; reply->bytes[8] = 4;
    if (message == 0x44) { ++binds; assert(size == 4 && data[0] == 1 && data[1] == 1 && !data[2] && !data[3]); fail = bind_error; }
    else if (message == 3) { ++subscriptions; assert(size == 4 && data[0] == 0x13 && data[1] == 1 && !data[2] && data[3] == 1); fail = subscribe_error; }
    else { ++commands; assert(message == 0x2f || message == 0x20); fail = command_error; if (transport_error) return -1; }
    if (fail) { reply->bytes[10] = 1; reply->bytes[12] = 3; }
    return 0;
}
static void append_tlv(struct jq_reply *reply, unsigned tag, const unsigned char *data, size_t size)
{
    unsigned char *tlv = reply->bytes + reply->size;
    tlv[0] = tag; tlv[1] = size; tlv[2] = 0;
    memcpy(tlv + 3, data, size);
    reply->size += 3 + size;
}

static void test_call_failure(void)
{
    unsigned char call[] = {1, 7, 9, 0, 1, 4, 0, 0};
    unsigned char reasons[] = {2, 9, 145, 0, 7, 146, 0};
    struct jq_reply indication = {.bytes = {4, 0, 0, 0x2e}, .size = 7};
    struct jq_reply snapshot = {.size = 7};
    assert(jv_last_call_failure() == CALL_FAIL_ERROR_UNSPECIFIED);
    append_tlv(&indication, 1, call, sizeof(call));
    append_tlv(&indication, 0x14, reasons, sizeof(reasons));
    voice_indication(&indication, NULL);
    assert(jv_last_call_failure() == CALL_FAIL_BUSY);

    /* A repeat with no reason must leave the reported cause available. */
    indication.size = 7;
    append_tlv(&indication, 1, call, sizeof(call));
    voice_indication(&indication, NULL);
    assert(jv_last_call_failure() == CALL_FAIL_BUSY);

    /* A new call can reuse an ID. A truncated cause array must not inherit
     * the previous call's cause. */
    indication.bytes[12] = 1;
    voice_indication(&indication, NULL);
    indication.bytes[12] = 9;
    append_tlv(&indication, 0x14, reasons, sizeof(reasons) - 1);
    voice_indication(&indication, NULL);
    assert(jv_last_call_failure() == CALL_FAIL_ERROR_UNSPECIFIED);

    /* A snapshot's 0x14 is UUS, not a reason. Its cause array is at 0x18. */
    reasons[5] = 157;
    append_tlv(&snapshot, 0x10, call, sizeof(call));
    append_tlv(&snapshot, 0x14, reasons, sizeof(reasons));
    voice_calls(&snapshot, 0);
    assert(jv_last_call_failure() == CALL_FAIL_ERROR_UNSPECIFIED);
    append_tlv(&snapshot, 0x18, reasons, sizeof(reasons));
    voice_calls(&snapshot, 0);
    assert(jv_last_call_failure() == CALL_FAIL_CONGESTION);

    call[1] = 8;
    reasons[4] = 8; reasons[5] = 0x92; reasons[6] = 1;
    indication.size = 7;
    append_tlv(&indication, 1, call, sizeof(call));
    append_tlv(&indication, 0x2a, reasons, sizeof(reasons));
    voice_indication(&indication, NULL);
    assert(last_end_reason == 0x192);
    assert(jv_last_call_failure() == CALL_FAIL_ERROR_UNSPECIFIED);
    jv_clear_call_failure();
    assert(last_end_reason == -1 && !call_ended[7] && !call_ended[8]);
}

int main(void)
{
    struct jq_reply reply;
    test_call_failure();
    assert(jv_query(0x38, NULL, 0, &reply) && !opens); /* No forwarding writes/queries through this API. */
    assert(jv_query(0x20, NULL, 1, &reply) && !opens);
    open_error = 1; assert(jv_query(0x2f, NULL, 0, &reply) && opens == 1 && !commands);
    open_error = 0; bind_error = 1;
    assert(jv_query(0x2f, NULL, 0, &reply) && binds == 1 && !subscriptions && !commands);
    bind_error = 0; subscribe_error = 1;
    assert(jv_query(0x2f, NULL, 0, &reply) && binds == 2 && subscriptions == 1 && !commands);
    subscribe_error = 0;
    assert(!jv_query(0x2f, NULL, 0, &reply) && binds == 3 && subscriptions == 2 && commands == 1);
    unsigned saved = opens;
    assert(!jv_query(0x2f, NULL, 0, &reply) && opens == saved && commands == 2);
    command_error = 1; assert(jv_query(0x20, NULL, 0, &reply) && commands == 3 && opens == saved);
    command_error = 0; transport_error = 1;
    assert(jv_query(0x20, NULL, 0, &reply) && commands == 4 && !voice_ready && voice_link.fd == -1);
    transport_error = 0;
    assert(!jv_query(0x2f, NULL, 0, &reply) && commands == 5 && opens == saved + 1);
    poll_error = 1; assert(jv_query(0x20, NULL, 0, &reply) && commands == 5 && !voice_ready);
    assert(closes >= 4 && polls >= 5);
    puts("PASS actual VOICE client: primary binding, event subscription, persistent serialized link, call end causes, bounded failures/reconnect, no retry of uncertain call commands; no real call made");
    return 0;
}
