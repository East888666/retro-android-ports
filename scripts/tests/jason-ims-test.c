/* Exercise the actual IMSA implementation; every endpoint is a fixture. */
#include <assert.h>
#include <string.h>
#include "../../devices/jason/kitkat/radio/ims.c"
static unsigned opens, closes, bindings, verifications, reads;
static int open_failure, transport_failure, qmi_failure, wrong_binding;
static unsigned fail_message, registration, legacy, sms, voice;
static unsigned registration_error, registration_network;
static int has_registration_error, has_registration_network;
static int malformed_registration_error, malformed_registration_network;
static int legacy_only, missing_registration, malformed_registration, omit_services;
static unsigned pdp_connected, pdp_error;
static int omit_pdp;
static void append(struct jq_reply *r, unsigned tag, const unsigned char *p, size_t n)
{
    assert(r->size + 3 + n <= sizeof(r->bytes));
    r->bytes[r->size++] = tag; r->bytes[r->size++] = n; r->bytes[r->size++] = 0;
    memcpy(r->bytes + r->size, p, n); r->size += n;
}
static void integer(struct jq_reply *r, unsigned tag, unsigned value, size_t n)
{
    unsigned char p[] = {value, value >> 8, value >> 16, value >> 24};
    append(r, tag, p, n);
}
int jq_link_open(unsigned service, struct jq_link *link)
{ assert(service == 0x21); ++opens; if (open_failure) return -1; link->fd = 99; return 0; }
void jq_link_close(struct jq_link *link)
{ if (link->fd >= 0) ++closes; link->fd = -1; }
int jq_link_exchange(struct jq_link *link, unsigned message, const unsigned char *data,
                     size_t size, struct jq_reply *reply, jq_indication_fn cb, void *opaque)
{
    unsigned char ok[] = {0,0,0,0}, error[] = {1,0,70,0};
    assert(link->fd == 99 && !cb && !opaque);
    assert(message == 0x33 || message == 0x34 || message == 0x20 || message == 0x21 || message == 0x28);
    if (message == 0x33) {
        const unsigned char expected[] = {0x10,4,0,0,0,0,0};
        assert(size == sizeof(expected) && !memcmp(data, expected, size)); ++bindings;
    } else assert(!data && !size);
    if (message == 0x34) ++verifications;
    if (message == 0x20) ++reads;
    if (transport_failure && message == fail_message) return -1;
    memset(reply, 0, sizeof(*reply)); reply->size = 7;
    append(reply, 2, qmi_failure && message == fail_message ? error : ok, 4);
    if (message == 0x34) integer(reply, 0x10, wrong_binding ? 1 : 0, 4);
    if (message == 0x20 && !missing_registration) {
        integer(reply, legacy_only ? 0x10 : 0x12, legacy_only ? legacy : registration,
                malformed_registration ? 2 : legacy_only ? 1 : 4);
        if (!legacy_only && has_registration_error)
            integer(reply, 0x11, registration_error, malformed_registration_error ? 1 : 2);
        if (!legacy_only && has_registration_network)
            integer(reply, 0x14, registration_network,
                    malformed_registration_network ? 1 : 4);
    }
    if (message == 0x21 && !omit_services) {
        integer(reply, 0x10, sms, 4); integer(reply, 0x11, voice, 4);
    }
    if (message == 0x28 && !omit_pdp) {
        integer(reply, 0x10, pdp_connected, 1); integer(reply, 0x11, pdp_error, 4);
    }
    return 0;
}
int main(void)
{
    struct ji_status s;
    assert(ji_read(NULL) && !opens);
    open_failure = 1; assert(ji_read(&s) && opens == 1); open_failure = 0;
    qmi_failure = 1; fail_message = 0x33;
    assert(ji_read(&s) && bindings == 1 && !verifications && !reads);
    qmi_failure = 0; wrong_binding = 1;
    assert(ji_read(&s) && bindings == 2 && verifications == 1 && !reads);
    wrong_binding = 0;
    assert(!ji_read(&s) && s.registration == 0 && s.has_sms && s.sms == 0 && s.has_voice && s.voice == 0);
    has_registration_error = has_registration_network = 1;
    registration_error = 403; registration_network = 1;
    assert(!ji_read(&s) && s.registration == 0 && s.has_registration_error &&
           s.registration_error_code == 403 && s.has_registration_network &&
           s.registration_network == 1);
    malformed_registration_error = 1;
    assert(ji_read(&s)); malformed_registration_error = 0;
    malformed_registration_network = 1;
    assert(ji_read(&s)); malformed_registration_network = 0;
    registration_network = 3;
    assert(ji_read(&s)); registration_network = 1;
    has_registration_error = has_registration_network = 0;
    assert(!ji_read(&s));
    unsigned saved_opens = opens, saved_bindings = bindings;
    registration = 2; sms = 2; voice = 2;
    assert(!ji_read(&s) && s.registration == 2 && s.sms == 2 && s.voice == 2);
    assert(opens == saved_opens && bindings == saved_bindings); /* Same client. */
    registration = 3; omit_services = 1;
    assert(!ji_read(&s) && s.registration == 3 && !s.has_sms && !s.has_voice);
    omit_services = 0; registration = 4;
    assert(ji_read(&s) && !ims_ready && ims_link.fd == -1);
    registration = 0; malformed_registration = 1; assert(ji_read(&s));
    malformed_registration = 0; missing_registration = 1; assert(ji_read(&s));
    missing_registration = 0; legacy_only = 1; legacy = 1;
    assert(!ji_read(&s) && s.registration == 2);
    legacy = 2; assert(ji_read(&s)); legacy_only = 0;
    sms = 3; assert(ji_read(&s)); sms = 0;
    voice = 0x100; assert(ji_read(&s)); voice = 0;
    qmi_failure = 1; fail_message = 0x20;
    assert(ji_read(&s) && !ims_ready); qmi_failure = 0;
    assert(!ji_read(&s)); saved_opens = opens;
    transport_failure = 1; fail_message = 0x21;
    assert(ji_read(&s) && !ims_ready && ims_link.fd == -1 && opens == saved_opens);
    transport_failure = 0;
    assert(!ji_read(&s) && opens == saved_opens + 1 && closes >= 7);
    assert(ji_poll() == 1); assert(ji_poll() == 0); /* Changed-state logger makes no configuration calls. */
    {
        struct ji_pdp_status pdp;
        assert(ji_read_pdp(NULL));
        pdp_error = 4;
        assert(!ji_read_pdp(&pdp) && pdp.has_connected && !pdp.connected && pdp.has_error && pdp.error == 4);
        pdp_connected = 1; pdp_error = 0;
        assert(!ji_read_pdp(&pdp) && pdp.connected);
        omit_pdp = 1; assert(!ji_read_pdp(&pdp) && !pdp.has_connected && !pdp.has_error); omit_pdp = 0;
        pdp_connected = 2; assert(ji_read_pdp(&pdp) && !ims_ready); pdp_connected = 0;
        pdp_error = 7; assert(ji_read_pdp(&pdp)); pdp_error = 0;
        transport_failure = 1; fail_message = 0x28; assert(ji_read_pdp(&pdp)); transport_failure = 0;
        assert(!ji_read_pdp(&pdp));
    }
    puts("PASS actual IMSA: verified primary binding, real/legacy registration, optional SMS/voice/PDP status, malformed/QMI/transport failures and reconnect; no IMS enablement, call or SMS");
    return 0;
}
