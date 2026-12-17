#include "pdc.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned char sent[32];
static size_t sent_size;
static int closed;
static int operation_error;
static int open_error;
static int exchange_error;
static int indication_error;
static int indication_token_missing;
static int indication_token_mismatch;
static int response_token_present = 1;
static int response_token_mismatch;

static void append(struct jq_reply *r, unsigned type, const unsigned char *p, size_t n)
{
    assert(r->size + n + 3 <= sizeof(r->bytes));
    r->bytes[r->size++] = type; r->bytes[r->size++] = (unsigned char)n;
    r->bytes[r->size++] = (unsigned char)(n >> 8);
    memcpy(r->bytes + r->size, p, n); r->size += n;
    r->bytes[5] = (unsigned char)(r->size - 7);
    r->bytes[6] = (unsigned char)((r->size - 7) >> 8);
}

int jq_link_open(unsigned service, struct jq_link *link)
{
    assert(service == 0x24);
    link->failure = JQ_FAILURE_NONE; link->system_error = 0;
    if (open_error) { link->failure = JQ_FAILURE_SERVICE_MISSING; return -1; }
    link->fd = 42; link->service = service; link->transaction = 0;
    return 0;
}
void jq_link_close(struct jq_link *link)
{
    if (link->fd == 42) closed++;
    else assert(link->fd == -1);
    link->fd = -1;
}
int jq_link_exchange(struct jq_link *link, unsigned message,
                     const unsigned char *payload, size_t size,
                     struct jq_reply *reply, jq_indication_fn callback, void *opaque)
{
    unsigned char result[] = {0, 0, 0, 0};
    unsigned char error[] = {1, 0, 14, 0};
    assert(link->service == 0x24 && message == 0x22 && callback && opaque);
    if (exchange_error) { link->failure = JQ_FAILURE_RESPONSE_TIMEOUT; return -1; }
    assert(size == 14 && size <= sizeof(sent)); memcpy(sent, payload, size); sent_size = size;
    assert(sent[0] == 1 && sent[1] == 4 && sent[3] == 1);
    assert(sent[7] == 0x10 && sent[8] == 4);
    memset(reply, 0, sizeof(*reply));
    reply->bytes[0] = 2;
    reply->bytes[1] = 1;
    reply->bytes[3] = 0x22;
    reply->size = 7;
    append(reply, 0x02, operation_error ? error : result, sizeof(result));
    if (response_token_present) {
        unsigned char response_token[4];
        memcpy(response_token, sent + 10, sizeof(response_token));
        if (response_token_mismatch) response_token[0] ^= 0xff;
        append(reply, 0x10, response_token, sizeof(response_token));
    }
    link->transaction = 1;
    return 0;
}
int jq_link_wait_indication(struct jq_link *link, unsigned message, unsigned timeout_ms,
                            jq_indication_match_fn match, void *opaque)
{
    /* Jason echoes the Get Selected Config transaction in its indication. */
    struct jq_reply indication = {{4, 1, 0, 0x22, 0, 0, 0}, 7};
    unsigned char token[] = {0x31, 0x4e, 0x53, 0x4a};
    unsigned char result[] = {0, 0};
    int match_result;
    unsigned char active[17] = {16};
    unsigned char pending[] = {2, 0xaa, 0x55};
    assert(link->fd == 42 && message == 0x22 && timeout_ms == 5000);
    if (indication_error) { link->failure = JQ_FAILURE_INDICATION_TIMEOUT; return -1; }
    for (unsigned i = 0; i < 16; ++i) active[i + 1] = (unsigned char)i;
    if (!indication_token_missing) {
        if (indication_token_mismatch) token[0] ^= 0xff;
        append(&indication, 0x10, token, sizeof(token));
    }
    append(&indication, 0x01, result, sizeof(result));
    append(&indication, 0x11, active, sizeof(active));
    append(&indication, 0x12, pending, sizeof(pending));
    match_result = match(&indication, opaque);
    if (!match_result) return 0;
    link->failure = match_result < 0 ? JQ_FAILURE_INDICATION_INVALID :
                                      JQ_FAILURE_INDICATION_TIMEOUT;
    return -1;
}

int main(void)
{
    struct jp_pdc_selected selected;
    struct jq_reply indication = {{4, 0, 0, 0x22, 0, 0, 0}, 7}, bad;
    unsigned char token[] = {0x31, 0x4e, 0x53, 0x4a};
    unsigned char result[] = {0, 0};
    unsigned char active[] = {3, 'C', 'M', 'C'};
    operation_error = 0;
    assert(jp_read_selected_config(&selected) == 0);
    assert(sent_size == 14 && sent[3] == 1 && sent[10] == 0x31);
    assert(selected.indication_result == 0 && selected.active_known && selected.active_size == 16);
    assert(selected.active_id[0] == 0 && selected.active_id[15] == 15);
    assert(selected.pending_known && selected.pending_size == 2 && selected.pending_id[0] == 0xaa);
    assert(selected.failure == JP_PDC_FAILURE_NONE);
    response_token_present = 0;
    assert(jp_read_selected_config(&selected) == 0);
    assert(selected.failure == JP_PDC_FAILURE_NONE && selected.active_known);
    response_token_present = 1;
    response_token_mismatch = 1;
    assert(jp_read_selected_config(&selected) < 0);
    assert(selected.failure == JP_PDC_FAILURE_TOKEN);
    response_token_mismatch = 0;
    indication_token_missing = 1;
    assert(jp_read_selected_config(&selected) == 0);
    assert(selected.pdc_indications_seen == 1 && !selected.last_token_known);
    indication_token_missing = 0;
    indication_token_mismatch = 1;
    assert(jp_read_selected_config(&selected) < 0);
    assert(selected.failure == JP_PDC_FAILURE_INDICATION_WAIT);
    assert(selected.transport_failure == JQ_FAILURE_INDICATION_TIMEOUT);
    assert(selected.pdc_indications_seen == 1 && selected.token_mismatches == 1);
    assert(selected.last_token_known && selected.last_token != 0x4a534e31);
    indication_token_mismatch = 0;
    append(&indication, 0x10, token, sizeof(token));
    append(&indication, 0x01, result, sizeof(result));
    append(&indication, 0x11, active, sizeof(active));
    assert(jp_parse_selected_indication(&indication, 0x4a534e31, &selected) == 0);
    assert(selected.active_size == 3 && !memcmp(selected.active_id, "CMC", 3));
    assert(jp_parse_selected_indication(&indication, 0x12345678, &selected) == 1);
    bad = indication; bad.bytes[22] = 9;
    assert(jp_parse_selected_indication(&bad, 0x4a534e31, &selected) < 0);
    operation_error = 1;
    assert(jp_read_selected_config(&selected) == 1);
    assert(selected.qmi_result == 1 && selected.qmi_error == 14);
    assert(selected.failure == JP_PDC_FAILURE_QMI_RESULT);
    assert(closed == 6);
    operation_error = 0; open_error = 1;
    assert(jp_read_selected_config(&selected) < 0);
    assert(selected.failure == JP_PDC_FAILURE_LINK_OPEN);
    assert(selected.transport_failure == JQ_FAILURE_SERVICE_MISSING);
    open_error = 0; exchange_error = 1;
    assert(jp_read_selected_config(&selected) < 0);
    assert(selected.failure == JP_PDC_FAILURE_QMI_EXCHANGE);
    assert(selected.transport_failure == JQ_FAILURE_RESPONSE_TIMEOUT);
    exchange_error = 0; indication_error = 1;
    assert(jp_read_selected_config(&selected) < 0);
    assert(selected.failure == JP_PDC_FAILURE_INDICATION_WAIT);
    assert(selected.transport_failure == JQ_FAILURE_INDICATION_TIMEOUT);
    assert(selected.pdc_indications_seen == 0 && !selected.token_mismatches);
    assert(!strcmp(jp_pdc_failure_name(selected.failure), "indication_wait"));
    puts("PASS PDC read-only request, selected IDs, QMI errors, and staged transport failures");
    return 0;
}
