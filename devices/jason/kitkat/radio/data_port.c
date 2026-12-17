/* SDM660 DPM hardware-port lease, matching netmgr_qmi_dpm.c.
 * Discover kernel endpoint/pipes; QMI shim needs no QMUX control port.
 * OPEN is guarded by WDA's invalid-endpoint reply and an idle physical link.
 * CLOSE applies only to an endpoint successfully OPENed by this instance.
 */
#include "data_port.h"
#include <stdint.h>
#include <string.h>
#include <net/if.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define RMNET_EXTENDED 0x89fd
#define RMNET_GET_EPID 3
#define RMNET_GET_EP_PAIR 16
struct rmnet_extended {
    uint32_t command;
    union { uint32_t values[5]; unsigned char bytes[20]; } u;
};
typedef char jdp_ioctl_size[sizeof(struct rmnet_extended) == 24 ? 1 : -1];
static int discover(unsigned *endpoint, unsigned *consumer, unsigned *producer)
{
    struct ifreq req;
    struct rmnet_extended ex;
    int fd = socket(AF_INET, SOCK_DGRAM, 0), rc = -1;
    if (fd < 0) return -1;
    memset(&req, 0, sizeof(req)); strcpy(req.ifr_name, "rmnet_ipa0");
    if (ioctl(fd, SIOCGIFFLAGS, &req) || (req.ifr_flags & IFF_UP)) goto done;
    memset(&ex, 0, sizeof(ex)); ex.command = RMNET_GET_EPID; req.ifr_data = (void *)&ex;
    if (ioctl(fd, RMNET_EXTENDED, &req)) goto done;
    *endpoint = ex.u.values[0];
    memset(&ex, 0, sizeof(ex)); ex.command = RMNET_GET_EP_PAIR;
    if (ioctl(fd, RMNET_EXTENDED, &req)) goto done;
    *consumer = ex.u.values[0]; *producer = ex.u.values[1];
    if (!*endpoint || *consumer > 31 || *producer > 31 || *consumer == *producer) goto done;
    rc = 0;
done:
    close(fd); return rc;
}
static unsigned u32(const unsigned char *p)
{ return jq_u16(p) | ((uint32_t)jq_u16(p + 2) << 16); }
static void put32(unsigned char *p, unsigned value)
{ for (unsigned i = 0; i < 4; ++i) p[i] = value >> (8 * i); }
static int exchange(struct jq_link *link, unsigned message, const unsigned char *data,
                    size_t size, struct jq_reply *reply, struct jw_error *error)
{
    const unsigned char *p; size_t n;
    reply->size = 0; error->message = message; error->result = error->code = 65535;
    if (jq_link_exchange(link, message, data, size, reply, NULL, NULL)) return -1;
    p = jq_tlv(reply, 2, &n);
    if (!p || n != 4) return -1;
    error->result = jq_u16(p); error->code = jq_u16(p + 2);
    return error->result || error->code ? -1 : 0;
}
static int wda_get(unsigned endpoint, struct jq_reply *reply, struct jw_error *error)
{
    struct jq_link wda = {.fd = -1};
    unsigned char get[] = {0x10,8,0,4,0,0,0,0,0,0,0};
    int rc;
    if (jq_link_open(0x1a, &wda)) return -1;
    put32(get + 7, endpoint);
    rc = exchange(&wda, 0x21, get, sizeof(get), reply, error);
    jq_link_close(&wda); return rc;
}
static int format(const struct jq_reply *reply, unsigned tag, struct jw_flag *out)
{
    const unsigned char *p; size_t n;
    p = jq_tlv(reply, tag, &n);
    if (!p) return 0;
    if (n != 4) return -1;
    out->known = 1; out->value = u32(p); return 0;
}
int jdp_open(struct jdp_port *port, struct jw_error *error)
{
    struct jq_reply reply;
    struct jw_error cleanup;
    const unsigned char *p; size_t n;
    unsigned char open[] = {0x11,17,0,1,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
    if (!port || !error) return -1;
    memset(port, 0, sizeof(*port)); port->link.fd = -1;
    error->message = 0; error->result = error->code = 65535;
    if (discover(&port->endpoint, &port->consumer, &port->producer)) return -1;
    /* Do not touch another stack's initialized hardware port. Only an explicit
     * InvalidArgument48 on this endpoint establishes the expected empty state. */
    if (!wda_get(port->endpoint, &reply, error) || error->result != 1 || error->code != 48) return -1;
    if (jq_link_open(0x2f, &port->link)) return -1;
    if (exchange(&port->link, 0x22, NULL, 0, &reply, error)) goto fail;
    p = jq_tlv(&reply, 0x10, &n);
    if (!p || n != 1 || *p != 1) goto fail;
    put32(open + 8, port->endpoint); put32(open + 12, port->consumer); put32(open + 16, port->producer);
    if (exchange(&port->link, 0x20, open, sizeof(open), &reply, error)) {
        if (error->result != 1 || !error->code) port->uncertain = 1;
        goto fail;
    }
    port->owned = 1;
    if (wda_get(port->endpoint, &reply, error) ||
        format(&reply, 0x11, &port->raw_ip) ||
        format(&reply, 0x12, &port->ul_aggregation) ||
        format(&reply, 0x13, &port->dl_aggregation)) goto fail;
    return 0;
fail:
    if (port->owned) {
        if (jdp_close(port, &cleanup)) *error = cleanup;
    } else jq_link_close(&port->link);
    return -1;
}
static int jdp_set_format(struct jdp_port *, unsigned, struct jw_error *);
int jdp_close(struct jdp_port *port, struct jw_error *error)
{
    struct jq_reply reply;
    struct jw_error restore_error;
    unsigned char close[] = {0x11,9,0,1,4,0,0,0,0,0,0,0};
    int rc = 0, restore_failed = 0;
    if (!port || !error) return -1;
    if (port->uncertain) return -1;
    if (port->owned) {
        if (port->link.fd < 0 || !port->endpoint) return -1;
        if (port->restore_format) {
            restore_failed = jdp_set_format(port, 0, error);
            if (restore_failed) restore_error = *error;
            if (!restore_failed) port->restore_format = 0;
        }
        put32(close + 8, port->endpoint);
        rc = exchange(&port->link, 0x21, close, sizeof(close), &reply, error);
        if (!rc) port->owned = 0;
        else port->uncertain = 1;
    }
    if (restore_failed) *error = restore_error;
    jq_link_close(&port->link); return rc || restore_failed ? -1 : 0;
}
static int jdp_set_format(struct jdp_port *port, unsigned protocol, struct jw_error *error)
{
    struct jq_link wda = {.fd = -1}; struct jq_reply reply;
    unsigned char request[] = {0x10,1,0,0, 0x11,4,0,2,0,0,0,
        0x12,4,0,0,0,0,0, 0x13,4,0,0,0,0,0,
        0x15,4,0,1,0,0,0, 0x16,4,0,0xd0,7,0,0,
        0x17,8,0,4,0,0,0,0,0,0,0};
    if (!port->owned || (protocol != 0 && protocol != 5) || jq_link_open(0x1a, &wda)) return -1;
    put32(request + 14, protocol); put32(request + 21, protocol);
    put32(request + 46, port->endpoint);
    int rc = exchange(&wda, 0x20, request, sizeof(request), &reply, error);
    jq_link_close(&wda);
    if (rc || wda_get(port->endpoint, &reply, error)) return -1;
    struct jw_flag raw = {0}, ul = {0}, dl = {0};
    if (format(&reply, 0x11, &raw) || format(&reply, 0x12, &ul) || format(&reply, 0x13, &dl) ||
        !raw.known || raw.value != 2 || !ul.known || ul.value != protocol ||
        !dl.known || dl.value != protocol) return -1;
    return 0;
}
int jdp_qmap(struct jdp_port *port, struct jw_error *error)
{
    if (!port->owned || port->restore_format || !port->raw_ip.known || port->raw_ip.value != 2 ||
        !port->ul_aggregation.known || port->ul_aggregation.value ||
        !port->dl_aggregation.known || port->dl_aggregation.value) return -1;
    /* Mark before SET so an uncertain reply still gets one restore attempt. */
    port->restore_format = 1;
    return jdp_set_format(port, 5, error);
}
