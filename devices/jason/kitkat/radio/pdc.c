/* Read-only QMI PDC Get Selected Config (message 0x22).
 * This reports the modem's current software MCFG ID; it never selects,
 * loads, activates or deactivates a profile.
 */
#include "pdc.h"
#include <string.h>

static unsigned u32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) |
        ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

int jp_parse_selected_indication(const struct jq_reply *reply, unsigned token,
                                 struct jp_pdc_selected *selected)
{
    const unsigned char *p;
    size_t n;
    struct jp_pdc_selected parsed;
    if (!reply || !selected || reply->size < 7 ||
        jq_validate_indication(reply->bytes, reply->size) ||
        jq_u16(reply->bytes + 3) != 0x22) return 1;
    memset(&parsed, 0, sizeof(parsed));
    /* Token is optional in this indication schema. This one-shot query owns
     * a fresh PDC socket, so an absent token is unambiguous; if present it
     * must match the request. */
    p = jq_tlv(reply, 0x10, &n);
    if (p && n != 4) return -1;
    if (p && u32(p) != token) return 1;
    p = jq_tlv(reply, 0x01, &n);
    if (!p || n != 2) return -1;
    parsed.indication_result = jq_u16(p);
    p = jq_tlv(reply, 0x11, &n);
    if (p) {
        if (!n || p[0] != n - 1) return -1;
        parsed.active_known = 1;
        parsed.active_size = p[0];
        memcpy(parsed.active_id, p + 1, parsed.active_size);
    } else if (!parsed.indication_result) {
        return -1;
    }
    p = jq_tlv(reply, 0x12, &n);
    if (p) {
        if (!n || p[0] != n - 1) return -1;
        parsed.pending_known = 1;
        parsed.pending_size = p[0];
        memcpy(parsed.pending_id, p + 1, parsed.pending_size);
    }
    *selected = parsed;
    return 0;
}

struct jp_wait {
    unsigned token;
    unsigned indications_seen, token_mismatches;
    unsigned last_token_known, last_token;
    int complete;
    int failed;
    struct jp_pdc_selected selected;
};

static void capture_indication(const struct jq_reply *reply, void *opaque)
{
    struct jp_wait *wait = opaque;
    const unsigned char *token;
    size_t token_size;
    int rc;
    if (reply->size < 7 || jq_validate_indication(reply->bytes, reply->size) ||
        jq_u16(reply->bytes + 3) != 0x22) return;
    ++wait->indications_seen;
    token = jq_tlv(reply, 0x10, &token_size);
    if (token) {
        if (token_size != 4) { wait->failed = 1; return; }
        wait->last_token_known = 1;
        wait->last_token = u32(token);
        if (wait->last_token != wait->token) {
            ++wait->token_mismatches;
            return;
        }
    }
    rc = jp_parse_selected_indication(reply, wait->token, &wait->selected);
    if (!rc) wait->complete = 1;
    else if (rc < 0) wait->failed = 1;
}

static int wait_for_selected_indication(const struct jq_reply *reply, void *opaque)
{
    struct jp_wait *wait = opaque;
    capture_indication(reply, wait);
    if (wait->failed) return -1;
    return wait->complete ? 0 : 1;
}

const char *jp_pdc_failure_name(enum jp_pdc_failure failure)
{
    switch (failure) {
    case JP_PDC_FAILURE_NONE: return "none";
    case JP_PDC_FAILURE_LINK_OPEN: return "link_open";
    case JP_PDC_FAILURE_QMI_EXCHANGE: return "qmi_exchange";
    case JP_PDC_FAILURE_REPLY_FORMAT: return "reply_format";
    case JP_PDC_FAILURE_RESULT_TLV: return "result_tlv";
    case JP_PDC_FAILURE_QMI_RESULT: return "qmi_result";
    case JP_PDC_FAILURE_TOKEN: return "token";
    case JP_PDC_FAILURE_INDICATION_INVALID: return "indication_invalid";
    case JP_PDC_FAILURE_INDICATION_WAIT: return "indication_wait";
    case JP_PDC_FAILURE_INDICATION_RESULT: return "indication_result";
    }
    return "unknown";
}

int jp_read_selected_config(struct jp_pdc_selected *selected)
{
    struct jq_link link = {.fd = -1};
    struct jq_reply reply;
    struct jp_wait wait;
    const unsigned token = 0x4a534e31; /* "JSN1", unique to this one-shot probe. */
    unsigned char request[] = {
        0x01, 0x04, 0, 0x01, 0, 0, 0, /* configuration type: software */
        0x10, 0x04, 0, 0x31, 0x4e, 0x53, 0x4a /* async token */
    };
    const unsigned char *p;
    size_t n;
    int rc = -1;
    if (!selected) return -1;
    memset(selected, 0, sizeof(*selected));
    memset(&wait, 0, sizeof(wait)); wait.token = token;
    if (jq_link_open(0x24, &link)) {
        selected->failure = JP_PDC_FAILURE_LINK_OPEN;
        selected->transport_failure = link.failure; selected->system_error = link.system_error;
        goto done;
    }
    if (jq_link_exchange(&link, 0x22, request, sizeof(request), &reply,
                         capture_indication, &wait)) {
        selected->failure = JP_PDC_FAILURE_QMI_EXCHANGE;
        selected->transport_failure = link.failure; selected->system_error = link.system_error;
        goto done;
    }
    if (jq_validate_reply(reply.bytes, reply.size, 0x22, link.transaction)) {
        selected->failure = JP_PDC_FAILURE_REPLY_FORMAT; goto done;
    }
    p = jq_tlv(&reply, 0x02, &n);
    if (!p || n != 4) { selected->failure = JP_PDC_FAILURE_RESULT_TLV; goto done; }
    selected->qmi_result = jq_u16(p);
    selected->qmi_error = jq_u16(p + 2);
    if (selected->qmi_result || selected->qmi_error) {
        selected->failure = JP_PDC_FAILURE_QMI_RESULT; rc = 1; goto done;
    }
    /* The response Token TLV is optional in libqmi's PDC schema. The token
     * must still match on the asynchronous Get Selected Config indication. */
    p = jq_tlv(&reply, 0x10, &n);
    if (p && (n != 4 || u32(p) != token)) {
        selected->failure = JP_PDC_FAILURE_TOKEN; goto done;
    }
    if (wait.failed) { selected->failure = JP_PDC_FAILURE_INDICATION_INVALID; goto done; }
    if (!wait.complete && jq_link_wait_indication(&link, 0x22, 5000,
                                                  wait_for_selected_indication, &wait)) {
        selected->failure = JP_PDC_FAILURE_INDICATION_WAIT;
        selected->transport_failure = link.failure; selected->system_error = link.system_error;
        goto done;
    }
    if (wait.failed || !wait.complete) {
        selected->failure = JP_PDC_FAILURE_INDICATION_INVALID; goto done;
    }
    *selected = wait.selected;
    rc = selected->indication_result ? 1 : 0;
    if (rc) selected->failure = JP_PDC_FAILURE_INDICATION_RESULT;
done:
    selected->pdc_indications_seen = wait.indications_seen;
    selected->token_mismatches = wait.token_mismatches;
    selected->last_token_known = wait.last_token_known;
    selected->last_token = wait.last_token;
    jq_link_close(&link);
    return rc;
}
