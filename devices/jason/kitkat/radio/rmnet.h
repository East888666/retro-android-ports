#ifndef JASON_RMNET_H
#define JASON_RMNET_H
#include <stdint.h>
#include <stddef.h>
#define JRN_PHYSICAL "rmnet_ipa0"
#define JRN_VIRTUAL "rmnet_ims0"
#define JRN_VND_ID 31
#define JRN_MUX 1
#define JRN_LOCAL_VIRTUAL "rmnet_imsll0"
#define JRN_LOCAL_VND_ID 30
#define JRN_LOCAL_MUX 2
struct jrn_state {
    int fd;
    uint32_t pid, sequence;
    unsigned associated, vnd, physical_ep, virtual_ep;
    unsigned last_message, last_code, uncertain;
    unsigned link_local;
};
/* Legacy NETLINK31 wire payload, not modern rtnetlink kind=rmnet. */
struct jrn_packet { unsigned char bytes[72]; };
unsigned jrn_u16(const unsigned char *);
uint32_t jrn_u32(const unsigned char *);
void jrn_put16(unsigned char *, unsigned);
void jrn_put32(unsigned char *, uint32_t);
int jrn_open(struct jrn_state *);
void jrn_close(struct jrn_state *);
/* Validates source kernel PID, sequence and complete reply envelope. */
int jrn_exchange(struct jrn_state *, const struct jrn_packet *, struct jrn_packet *);
/* Caller owns the shared IMS lock, checks readiness and idle interfaces.
 * Only software rmnet state, no physical IPA ioctls, flags, IP or routes. */
int jrn_inspect(struct jrn_state *, unsigned *associated, unsigned *vnd_absent);
int jrn_prepare(struct jrn_state *);
/* Secondary lane borrows an existing project-owned physical association. */
int jrn_prepare_local(struct jrn_state *, const struct jrn_state *base);
int jrn_prepare_primary(struct jrn_state *);
int jrn_release_vnd(struct jrn_state *);
int jrn_release(struct jrn_state *);
struct jw_runtime;
/* Install real WDS IPv6 on the owned DOWN VND with NODAD. Only the
 * link-local lane gets an on-link prefix route and scoped UDP bind.
 * No packets, default routes or physical-interface changes. VND deletion
 * removes the address. Requires a successfully prepared owned topology. */
int jrn_bind_ipv6(const struct jrn_state *, const struct jw_runtime *);
#endif
