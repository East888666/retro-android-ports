#ifndef JASON_WDS_H
#define JASON_WDS_H
#include "qmi.h"
#define JW_MAX_PROFILES 255
struct jw_flag { unsigned known, value; };
struct jw_profile {
    unsigned index;
    char apn[151];
    struct jw_flag ims_apn, pdp_type, disabled, pcscf_pco, im_cn;
    unsigned has_apn_mask;
    uint64_t apn_mask;
};
struct jw_snapshot {
    unsigned subscription, count;
    struct jw_profile profiles[JW_MAX_PROFILES];
};
struct jw_error { unsigned message, result, code; };
/* Client binding is volatile. Never starts/stops data or writes profiles. */
int jw_read(struct jw_snapshot *, struct jw_error *);
struct jw_session {
    struct jq_link link;
    uint32_t handle;
    unsigned profile, family, uncertain, stop_attempted;
    unsigned has_end_reason, end_reason, has_verbose_reason, verbose_type, verbose_reason;
};
/* Explicit, manual, transient test only. Does not establish a routed IMS stack. */
int jw_start_ims(struct jw_session *, unsigned ip_family, unsigned endpoint, unsigned mux_id, struct jw_error *);
/* Select one existing enabled profile by exact APN and start it. Caller must
 * initialize the session to zero with link.fd=-1; live/uncertain reuse fails. */
int jw_start_apn(struct jw_session *, const char *apn, unsigned ip_family,
                 unsigned endpoint, unsigned mux_id, struct jw_error *);
/* Dedicated AP-to-modem IPv6 link. Does not select or edit an APN profile. */
int jw_start_modem_link_local(struct jw_session *, unsigned endpoint,
                              unsigned mux_id, struct jw_error *);
struct jw_runtime {
    struct jw_flag family, ipv4, ipv6, gateway4, gateway6, subnet4, dns4_count,
        dns6_count, pcscf_v4, pcscf_v6, mtu;
    /* Wire addresses stay in memory; diagnostics print presence/count only.
     * SDM660 IDL uses 16 network-order bytes, not uint16 host-endian words. */
    unsigned char ipv4_address[4], gateway4_address[4], subnet4_address[4];
    unsigned char dns4_address[2][4], dns6_address[2][16];
    unsigned char ipv6_address[16], gateway6_address[16], pcscf6_address[20][16];
    unsigned ipv6_prefix, gateway6_prefix;
};
int jw_read_runtime(struct jw_session *, struct jw_runtime *, struct jw_error *);
/* Current status of this client's packet service, never a global snapshot.
 * 1=disconnected, 2=connected, 3=suspended, 4=authenticating. */
int jw_status(struct jw_session *, unsigned *, struct jw_error *);
int jw_stop(struct jw_session *, struct jw_error *);
#endif
