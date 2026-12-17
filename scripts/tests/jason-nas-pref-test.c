#include "nas.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct jq_reply mocked_reply, mocked_set_reply;
static const unsigned char *expected_set;
static size_t expected_set_size;
static unsigned set_count, get_count;
static int mock_query_error;

int jq_query(unsigned service, unsigned message, const unsigned char *data,
             size_t size, struct jq_reply *reply)
{
    assert(service == 3);
    if (message == 0x33) {
        ++set_count;
        assert(expected_set && size == expected_set_size && !memcmp(data, expected_set, size));
        *reply = mocked_set_reply;
        return 0;
    }
    assert((message == 0x73 || message == 0x34 || message == 0x4d) &&
           data == NULL && size == 0);
    if (message == 0x34) ++get_count;
    if (mock_query_error) return -1;
    *reply = mocked_reply;
    return 0;
}
static void append(struct jq_reply *r, unsigned tag, const unsigned char *p, size_t n)
{
    assert(r->size + 3 + n <= sizeof(r->bytes));
    r->bytes[r->size++] = tag;
    r->bytes[r->size++] = (unsigned char)n;
    r->bytes[r->size++] = (unsigned char)(n >> 8);
    memcpy(r->bytes + r->size, p, n);
    r->size += n;
    r->bytes[5] = (unsigned char)(r->size - 7);
    r->bytes[6] = (unsigned char)((r->size - 7) >> 8);
}

static struct jq_reply response(unsigned message)
{
    struct jq_reply r;
    memset(&r, 0, sizeof(r));
    r.bytes[0] = 2;
    r.bytes[1] = 1;
    r.bytes[3] = (unsigned char)message;
    r.size = 7;
    return r;
}

static void network_mode_test(void)
{
    const unsigned char success[] = {0, 0, 0, 0};
    const unsigned char rejected[] = {1, 0, 71, 0};
    const unsigned char set_lte[] = {0x11, 2, 0, 0x1c, 0, 0x17, 1, 0, 0};
    const unsigned char set_gsm[] = {0x11, 2, 0, 0x04, 0, 0x17, 1, 0, 0};
    const unsigned char set_umts[] = {
        0x11, 2, 0, 0x0c, 0, 0x17, 1, 0, 0, 0x19, 4, 0, 2, 0, 0, 0
    };
    const struct {
        enum jn_network_mode mode;
        const unsigned char *request;
        size_t size;
        unsigned char bits[2];
    } cases[] = {
        {JN_NETWORK_LTE_GSM_WCDMA, set_lte, sizeof(set_lte), {0x1c, 0}},
        {JN_NETWORK_WCDMA_PREFERRED, set_umts, sizeof(set_umts), {0x0c, 0}},
        {JN_NETWORK_GSM_ONLY, set_gsm, sizeof(set_gsm), {0x04, 0}},
    };
    enum jn_network_mode mode;

    mocked_set_reply = response(0x33);
    append(&mocked_set_reply, 2, success, sizeof(success));
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        mocked_reply = response(0x34);
        append(&mocked_reply, 2, success, sizeof(success));
        append(&mocked_reply, 0x11, cases[i].bits, sizeof(cases[i].bits));
        expected_set = cases[i].request;
        expected_set_size = cases[i].size;
        assert(!jn_read_network_mode(&mode) && mode == cases[i].mode);
        assert(!jn_set_network_mode(cases[i].mode));
    }
    assert(set_count == 3 && get_count == 6);
    expected_set = set_lte;
    expected_set_size = sizeof(set_lte);
    assert(jn_set_network_mode(JN_NETWORK_LTE_GSM_WCDMA)); /* readback still GSM */
    assert(set_count == 4 && get_count == 7);
    assert(jn_set_network_mode((enum jn_network_mode)99));
    assert(set_count == 4 && get_count == 7);

    mocked_set_reply = response(0x33);
    append(&mocked_set_reply, 2, rejected, sizeof(rejected));
    assert(jn_set_network_mode(JN_NETWORK_LTE_GSM_WCDMA));
    assert(set_count == 5 && get_count == 7);

    mocked_reply = response(0x34);
    append(&mocked_reply, 2, success, sizeof(success));
    /* Tag 0x16 is manual/automatic operator selection, not a RAT preference. */
    append(&mocked_reply, 0x16, cases[0].bits, 1);
    assert(jn_read_network_mode(&mode));
    append(&mocked_reply, 0x11, cases[0].bits, 1);
    assert(jn_read_network_mode(&mode));
    mocked_reply = response(0x34);
    append(&mocked_reply, 2, success, sizeof(success));
    append(&mocked_reply, 0x11, (const unsigned char[]){0x1e, 0}, 2);
    assert(jn_read_network_mode(&mode)); /* Unknown mixture: do not pretend it is mode 9. */
    puts("PASS NAS preferred network wire encoding, readback and failure handling");
}

static void lte_service_test(void)
{
    const unsigned char success[] = {0, 0, 0, 0};
    const unsigned char available[] = {2, 2, 0};
    const unsigned char ims_supported[] = {1};
    const unsigned char voice_3gpp[] = {3, 0, 0, 0};
    struct jq_reply r = response(0x4d);
    struct jn_lte_service service;

    append(&r, 2, success, sizeof(success));
    assert(!jn_parse_lte_service(&r, &service));
    assert(service.status == -1 && service.true_status == -1 &&
           service.ims_voice_support == -1 && service.voice_domain == -1);
    append(&r, 0x14, available, sizeof(available));
    append(&r, 0x29, ims_supported, sizeof(ims_supported));
    mocked_reply = r;
    append(&mocked_reply, 0x2a, voice_3gpp, sizeof(voice_3gpp));
    assert(!jn_read_lte_service(&service));
    assert(service.status == 2 && service.true_status == 2 &&
           service.ims_voice_support == 1 && service.voice_domain == 3);
    /* A truncated domain must not become either 3GPP or an absent tag. */
    append(&r, 0x2a, voice_3gpp, 1);
    assert(jn_parse_lte_service(&r, &service));
    puts("PASS NAS LTE status and voice domain response parser");
}

int main(void)
{
    struct jq_reply r = response(0x73), bad;
    struct jn_ims_pref pref;
    const unsigned char success[] = {0, 0, 0, 0};
    const unsigned char rejected[] = {1, 0, 71, 0};
    const unsigned char lte_voice_sms[] = {8, 3, 0, 0, 0, 0, 0, 0, 0};
    const unsigned char malformed[] = {8, 3};

    append(&r, 2, success, sizeof(success));
    append(&r, 0x10, lte_voice_sms, sizeof(lte_voice_sms));
    assert(!jn_parse_ims_pref(&r, &pref));
    assert(pref.known && pref.sys_mode == 8 && pref.call_types == 3);
    mocked_reply = r;
    assert(!jn_read_ims_pref(&pref));
    assert(pref.known && pref.sys_mode == 8 && pref.call_types == 3);
    mock_query_error = 1;
    assert(jn_read_ims_pref(&pref));
    mock_query_error = 0;

    bad = response(0x73);
    append(&bad, 2, success, sizeof(success));
    assert(!jn_parse_ims_pref(&bad, &pref) && !pref.known);

    bad = response(0x73);
    append(&bad, 2, success, sizeof(success));
    append(&bad, 0x10, malformed, sizeof(malformed));
    assert(jn_parse_ims_pref(&bad, &pref));

    bad = response(0x73);
    append(&bad, 2, rejected, sizeof(rejected));
    assert(jn_parse_ims_pref(&bad, &pref));

    bad = r;
    bad.bytes[1] = 2;
    assert(jn_parse_ims_pref(&bad, &pref));
    puts("PASS NAS IMS preference response parser");
    network_mode_test();
    lte_service_test();
    return 0;
}
