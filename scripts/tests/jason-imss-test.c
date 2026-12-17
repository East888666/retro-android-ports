/* Exercise actual IMSS parsing with fixture-only modem endpoints. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../devices/jason/kitkat/radio/imss.c"

static unsigned opens, closes, binds, reads, sets;
static int open_failure, exchange_failure, qmi_failure, malformed, omit, ignore_set;
static unsigned fail_message = 0x98;
static unsigned char config[5] = {1, 0, 1, 1, 0};
static size_t network_mask_size = 8;

int jq_link_open(unsigned service, struct jq_link *link)
{
    assert(service == 0x12); ++opens;
    if (open_failure) return -1;
    link->fd = 88; return 0;
}
void jq_link_close(struct jq_link *link)
{ if (link->fd >= 0) ++closes; link->fd = -1; }
static void tlv(struct jq_reply *r, unsigned tag, const unsigned char *p, size_t n)
{
    assert(r->size + 3 + n <= sizeof(r->bytes));
    r->bytes[r->size++] = tag; r->bytes[r->size++] = n; r->bytes[r->size++] = 0;
    memcpy(r->bytes + r->size, p, n); r->size += n;
}
int jq_link_exchange(struct jq_link *link, unsigned message,
                     const unsigned char *data, size_t size,
                     struct jq_reply *reply, jq_indication_fn cb, void *opaque)
{
    const unsigned char success[] = {0, 0, 0, 0};
    const unsigned char failure[] = {1, 0, 70, 0};
    const unsigned char primary[] = {1, 4, 0, 0, 0, 0, 0};
    assert(link->fd == 88 && !cb && !opaque);
    memset(reply, 0, sizeof(*reply)); reply->size = 7;
    if (message == 0x98) {
        assert(size == sizeof(primary) && !memcmp(data, primary, size)); ++binds;
    } else if (message == 0x90) {
        assert(message == 0x90 && !data && !size); ++reads;
    } else {
        const unsigned char enable[] = {0x18,1,0,1};
        const unsigned char disable[] = {0x18,1,0,0};
        assert(message == 0x8f && (size == sizeof(enable) || size == sizeof(disable)));
        assert(!memcmp(data, enable, size) || !memcmp(data, disable, size));
        ++sets;
    }
    if (exchange_failure && message == fail_message) return -1;
    {
        int failed = qmi_failure && message == fail_message;
        tlv(reply, 2, failed ? failure : success, 4);
        if (message == 0x8f && !failed && !ignore_set) config[3] = data[3];
    }
    if (message == 0x90 && !omit) {
        const unsigned char network_mask[] = {2, 0, 0, 0, 0, 0, 0, 0x80};
        tlv(reply, 0x14, network_mask, network_mask_size);
        for (unsigned i = 0; i < 5; ++i) {
            if (malformed && i == 0) { const unsigned char bad[] = {2}; tlv(reply, 0x11, bad, 1); }
            else tlv(reply, (unsigned[]){0x11, 0x13, 0x15, 0x19, 0x1b}[i], &config[i], 1);
        }
    }
    return 0;
}

int main(void)
{
    struct jis_status status;
    struct jis_error error;
    assert(jis_read(NULL, &error) && !opens);
    open_failure = 1; assert(jis_read(&status, &error) && opens == 1); open_failure = 0;
    qmi_failure = 1; assert(jis_read(&status, &error) && error.message == 0x98 && binds == 1 && !reads);
    qmi_failure = 0;
    assert(!jis_read(&status, &error) && status.volte.known && status.volte.value == 1 &&
           status.mobile_data.known && !status.mobile_data.value && status.wifi_calling.value == 1 &&
           status.ims.value == 1 && status.sms.known && !status.sms.value);
    assert(binds == 2 && reads == 1 && closes == 2);
    assert(status.network_service_mask_known && status.network_service_mask == UINT64_C(0x8000000000000002));
    network_mask_size = 4;
    assert(!jis_read(&status, &error) && status.volte.known && !status.network_service_mask_known);
    network_mask_size = 8;
    omit = 1;
    assert(!jis_read(&status, &error) && !status.volte.known && !status.sms.known &&
           !status.network_service_mask_known);
    omit = 0; malformed = 1; assert(jis_read(&status, &error)); malformed = 0;
    exchange_failure = 1; assert(jis_read(&status, &error) && error.message == 0x98);
    exchange_failure = 0;
    fail_message = 0x90; qmi_failure = 1;
    assert(jis_read(&status, &error) && error.message == 0x90 && error.result == 1 && error.code == 70);
    qmi_failure = 0; exchange_failure = 1;
    assert(jis_read(&status, &error) && error.message == 0x90 && error.result == 65535);
    exchange_failure = 0;
    config[3] = 1;
    assert(!jis_set_ims_enabled(0, &error) && config[3] == 0 && sets == 1 &&
           config[0] == 1 && config[1] == 0 && config[2] == 1 && config[4] == 0);
    assert(!jis_set_ims_enabled(1, &error) && config[3] == 1 && sets == 2);
    fail_message = 0x8f; qmi_failure = 1;
    assert(jis_set_ims_enabled(0, &error) && error.message == 0x8f && config[3] == 1);
    qmi_failure = 0; ignore_set = 1;
    assert(jis_set_ims_enabled(0, &error) && config[3] == 1);
    ignore_set = 0; omit = 1;
    {
        unsigned previous_sets = sets;
        assert(jis_set_ims_enabled(0, &error) && sets == previous_sets);
    }
    omit = 0;
    assert(jis_set_ims_enabled(2, &error));
    puts("PASS actual IMSS client: primary bind, config read, guarded IMS-only SET 0x8f/TLV0x18, preserved settings and verified readback; transport/QMI failures stop without retry");
    return 0;
}
