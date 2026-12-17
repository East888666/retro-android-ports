/* KitKat WDS owner: one cmnet/IMS APN on mux1 and a separate, scoped
 * modem-local link on mux2 for the donor DPL. The two share DPM and IPA.
 * DCM/SIP registration is separate. */
#include "data.h"
#include "data_port.h"
#include "rmnet.h"
#include "ims_ipa.h"
#include <cutils/properties.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static struct {
    int lease, initialized, blocked, record, active, links_attempted;
    int framework_lease, dcm_lease, base_ready, physical_attempted;
#ifdef JASON_IMS_DONOR
    unsigned datad_leases;
    struct jw_session local_wds;
    struct jrn_state local_rmnet;
    struct jw_runtime local_runtime;
#endif
    unsigned family;
    char apn[6];
    struct jw_session wds;
    struct jdp_port port;
    struct jrn_state rmnet;
    struct jw_runtime runtime;
} owner;
static int failure = PDP_FAIL_ERROR_UNSPECIFIED;

#define JD_LEASE_FRAMEWORK 0
#define JD_LEASE_DCM 1

static void initialize(void)
{
    char state[PROPERTY_VALUE_MAX];
    if (!owner.initialized) {
        memset(&owner, 0, sizeof(owner)); owner.initialized = 1;
        owner.lease = owner.wds.link.fd = owner.port.link.fd = owner.rmnet.fd = -1;
#ifdef JASON_IMS_DONOR
        owner.local_wds.link.fd = owner.local_rmnet.fd = -1;
#endif
    }
    if (owner.lease < 0) {
        property_get("sys.jason.radio.data", state, "");
        /* Includes a diagnostic process that failed since the previous request. */
        if (*state) owner.blocked = 1;
    }
}
static void response(struct jd_call *out, int status)
{
    memset(out, 0, sizeof(*out));
    out->ril.status = status; out->ril.suggestedRetryTime = -1;
    out->ril.type = out->type; out->ril.ifname = out->ifname;
    out->ril.addresses = out->addresses; out->ril.dnses = out->dnses;
    out->ril.gateways = out->gateways;
}
static int snapshot(struct jd_call *out)
{
    char ip[INET6_ADDRSTRLEN], dns[2][INET6_ADDRSTRLEN] = {{0}};
    const struct jw_runtime *r = &owner.runtime;
    response(out, owner.active ? PDP_FAIL_NONE : failure);
    out->ril.cid = 1; out->ril.active = owner.active;
    strcpy(out->type, owner.family == 4 ? "IP" : "IPV6");
    if (!owner.active) return 0;
    strcpy(out->ifname, JRN_VIRTUAL);
    unsigned family = owner.family == 4 ? AF_INET : AF_INET6;
    const void *address = owner.family == 4 ? (const void *)r->ipv4_address : r->ipv6_address;
    if (!inet_ntop(family, address, ip, sizeof(ip))) return -1;
    snprintf(out->addresses, sizeof(out->addresses), "%s/%u", ip, owner.family == 4 ? 32 : 128);
    unsigned count = owner.family == 4 ? r->dns4_count.value : r->dns6_count.value;
    if (count > 2) return -1;
    for (unsigned i = 0; i < count; ++i) {
        address = owner.family == 4 ? (const void *)r->dns4_address[i] : r->dns6_address[i];
        if (!inet_ntop(family, address, dns[i], sizeof(dns[i]))) return -1;
    }
    snprintf(out->dnses, sizeof(out->dnses), "%s%s%s", dns[0], count == 2 ? " " : "", dns[1]);
    /* Return only a gateway read back from WDS. KitKat uses this field to
     * populate LinkProperties and install the default route; never infer one. */
    if (owner.family == 4 && r->gateway4.known && r->gateway4.value) {
        if (!inet_ntop(AF_INET, r->gateway4_address, ip, sizeof(ip))) return -1;
        strcpy(out->gateways, ip);
    } else if (owner.family == 6 && r->gateway6.known && r->gateway6.value) {
        if (!inet_ntop(AF_INET6, r->gateway6_address, ip, sizeof(ip))) return -1;
        strcpy(out->gateways, ip);
    }
    return 0;
}
static void block(void)
{
    owner.blocked = 1;
    (void)property_set("sys.jason.radio.data", "uncertain");
    jd_log("owner uncertain; no automatic START/STOP retry; reboot/read-only inspection required");
}
static int has_leases(void)
{
    return owner.framework_lease || owner.dcm_lease;
}
static int add_lease(int kind)
{
    if (kind == JD_LEASE_FRAMEWORK) owner.framework_lease = 1;
    else if (kind == JD_LEASE_DCM) owner.dcm_lease = 1;
    else return -1;
    return 0;
}
static int local_in_use(void)
{
#ifdef JASON_IMS_DONOR
    return owner.datad_leases != 0;
#else
    return 0;
#endif
}

/* Called under mutex. Start this base once for either lane. */
static int acquire_base(const char **stage, struct jw_error *error)
{
    if (owner.base_ready) return 0;
    *stage = "lock";
    owner.lease = jd_lock();
    if (owner.lease < 0) return -1;
    *stage = "ownership-marker";
    if (property_set("sys.jason.radio.data", "owned")) { block(); return -1; }
    *stage = "interfaces-idle";
    if (jd_idle()) return -1;
    *stage = "rmnet-open";
    if (jrn_open(&owner.rmnet)) return -1;
    *stage = "rmnet-prepare";
    if (jrn_prepare(&owner.rmnet)) return -1;
    *stage = "dpm-open";
    if (jdp_open(&owner.port, error)) return -1;
    *stage = "wda-qmap";
    if (jdp_qmap(&owner.port, error)) return -1;
    *stage = "ipa-initialize";
    if (jip_initialize(&owner.rmnet, &owner.port)) return -1;
    owner.base_ready = 1;
    return 0;
}

static int release_base(void)
{
    struct jw_error e;
    if (owner.blocked || owner.port.uncertain || owner.rmnet.uncertain) {
        block(); return -1;
    }
    if (owner.physical_attempted) {
        if (jip_set_up(JRN_PHYSICAL, 0)) { block(); return -1; }
        owner.physical_attempted = 0;
    }
    if (owner.rmnet.fd >= 0 && (owner.rmnet.associated || owner.rmnet.vnd ||
        owner.rmnet.physical_ep || owner.rmnet.virtual_ep)) {
        if (jrn_release(&owner.rmnet)) { block(); return -1; }
    }
    if (jdp_close(&owner.port, &e)) { block(); return -1; }
    if (owner.rmnet.fd >= 0) jrn_close(&owner.rmnet);
    if (owner.lease >= 0 && property_set("sys.jason.radio.data", "")) { block(); return -1; }
    if (owner.lease >= 0) jd_unlock(owner.lease);
    owner.lease = -1;
    owner.base_ready = 0;
    return 0;
}

static int release(void)
{
    struct jw_error e;
    if (owner.blocked || owner.wds.uncertain || owner.port.uncertain || owner.rmnet.uncertain) {
        block(); return -1;
    }
    /* A live or uncertain call keeps its mapping. Stop only this client's WDS. */
    if (jw_stop(&owner.wds, &e)) { block(); return -1; }
    if (owner.links_attempted) {
        if (jip_set_up(JRN_VIRTUAL, 0)) { block(); return -1; }
        owner.links_attempted = 0;
    }
    owner.active = 0;
    owner.framework_lease = owner.dcm_lease = 0;
    if (!local_in_use()) return release_base();
    /* Deleting mux1's VND also removes its old addresses before a restart. */
    if (jrn_release_vnd(&owner.rmnet)) { block(); return -1; }
    return 0;
}
static int observe(void)
{
    unsigned status; struct jw_error e;
    if (owner.blocked) return -1;
    if (!owner.active) return 0;
    if (jw_status(&owner.wds, &status, &e)) return -1;
    if (status == 1) {
        /* An explicit client DISCONNECTED status proves the call is gone;
         * STOP after this can return NO_EFFECT. Do not send it needlessly. */
        owner.wds.handle = 0;
        if (release()) return -1;
        failure = PDP_FAIL_ERROR_UNSPECIFIED; return 1;
    }
    if (status != 2 && status != 3) return -1;
    int active = status == 2 ? 2 : 1;
    if (active != owner.active) { owner.active = active; return 1; }
    return 0;
}
static int numeric(const char *s, unsigned max, unsigned *out)
{
    unsigned v = 0;
    if (!s || !*s || strnlen(s, 12) > 10) return -1;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9' || v > (UINT_MAX - (*s - '0')) / 10) return -1;
        v = v * 10 + (*s - '0');
    }
    if (v > max) return -1;
    *out = v; return 0;
}
static int setup(const void *data, size_t size, struct jd_call *out, int lease_kind)
{
    const char *const *p = data;
    unsigned rat, profile, auth, family = 0;
    int status = PDP_FAIL_SERVICE_OPTION_NOT_SUPPORTED, rc = 0;
    const char *stage = "validate";
    struct jw_error e = {0,65535,65535};
    if (!out) return -1;
    response(out, PDP_FAIL_ERROR_UNSPECIFIED);
    if (!p || (size != 7 * sizeof(*p) && size != 8 * sizeof(*p)) ||
        numeric(p[0], 255, &rat) || numeric(p[1], 255, &profile) ||
        !p[2] || !p[6] || numeric(p[5], 3, &auth)) return -1;
    /* Refuse unsupported credentials/protocols before touching any device.
     * APN validation is bounded and allows only this port's known targets. */
    if (strnlen(p[2], 7) > 6 || strnlen(p[6], 8) > 7) return -1;
    if (!strcmp(p[2], "cmnet") && profile == 0 && !strcmp(p[6], "IP")) family = 4;
    /* KitKat's IMS APN is dual-stack, but this verified IPA/rmnet data path
     * configures one family per WDS client; prefer the tested IPv6 IMS path. */
    if (!strcmp(p[2], "ims") && profile == 2 &&
        (!strcmp(p[6], "IPV6") || !strcmp(p[6], "IPV4V6"))) family = 6;
    pthread_mutex_lock(&mutex); initialize();
    if (!family || (rat != 16 && rat != 1) || auth ||
        (p[3] && *p[3]) || (p[4] && *p[4]) ||
        (size == 8 * sizeof(*p) && p[7] && *p[7])) goto failed;
    if (owner.blocked) { status = PDP_FAIL_ERROR_UNSPECIFIED; goto failed; }
    if (owner.active) {
        if (observe() < 0) { status = PDP_FAIL_ERROR_UNSPECIFIED; goto failed; }
        if (owner.active) {
            if (owner.family != family || strcmp(owner.apn, p[2])) {
                status = PDP_FAIL_ONLY_SINGLE_BEARER_ALLOWED; goto failed;
            }
            rc = snapshot(out);
            if (!rc) {
                if (add_lease(lease_kind)) { rc = -1; response(out, PDP_FAIL_ERROR_UNSPECIFIED); }
            }
            goto done; /* Idempotent request, no second START. */
        }
    }
    /* KitKat retains an inactive context until explicit DEACTIVATE. Do not
     * reuse cid1 while a delayed teardown could still target that context. */
    if (owner.record) { status = PDP_FAIL_ONLY_SINGLE_BEARER_ALLOWED; goto failed; }
    status = PDP_FAIL_ERROR_UNSPECIFIED;
    if (acquire_base(&stage, &e)) {
        if (owner.lease < 0) { status = PDP_FAIL_INSUFFICIENT_RESOURCES; goto failed; }
        goto unwind;
    }
    owner.record = 0; owner.family = family; strcpy(owner.apn, p[2]);
    memset(&owner.runtime, 0, sizeof(owner.runtime));
    memset(&owner.wds, 0, sizeof(owner.wds)); owner.wds.link.fd = -1;
#define STEP(name, operation) do { stage = name; if (operation) goto unwind; } while (0)
    if (!owner.rmnet.vnd) STEP("rmnet-primary", jrn_prepare_primary(&owner.rmnet));
    STEP("wds-start", jw_start_apn(&owner.wds, p[2], family, owner.port.endpoint, JRN_MUX, &e));
    STEP("wds-runtime", jw_read_runtime(&owner.wds, &owner.runtime, &e));
    owner.links_attempted = 1; /* Configuration can partially apply before failing. */
    STEP("interface-address", jd_configure(&owner.runtime));
    unsigned service;
    if (!owner.physical_attempted) {
        owner.physical_attempted = 1;
        STEP("physical-up", jip_set_up(JRN_PHYSICAL, 1));
    }
    STEP("interface-up", jip_set_up(JRN_VIRTUAL, 1));
    STEP("wds-connected-readback", jw_status(&owner.wds, &service, &e) || service != 2);
#undef STEP
    owner.record = 1; owner.active = 2;
    if (add_lease(lease_kind)) { owner.record = 0; goto unwind; }
    if (snapshot(out)) { owner.record = 0; goto unwind; }
    jd_log("setup confirmed cid=1 owned WDS/QMAP/IPA interface; IMS registration is separate");
    if (!strcmp(p[2], "ims"))
        jd_log("IMS WDS metadata family=%u pcscf4_known=%u count=%u pcscf6_known=%u count=%u mtu_known=%u mtu=%u",
               owner.family, owner.runtime.pcscf_v4.known,
               owner.runtime.pcscf_v4.value, owner.runtime.pcscf_v6.known,
               owner.runtime.pcscf_v6.value, owner.runtime.mtu.known,
               owner.runtime.mtu.value);
    goto done;
unwind:
    /* Preserve a 3GPP-defined network rejection, never invent one from a
     * transport timeout or a different verbose-reason namespace. */
    if (owner.wds.has_verbose_reason && owner.wds.verbose_type == 6 &&
        owner.wds.verbose_reason > 0 && owner.wds.verbose_reason <= 127)
        status = owner.wds.verbose_reason;
    jd_log("setup failed stage=%s message=0x%04x result=%u code=%u wds-uncertain=%u rmnet-uncertain=%u",
           stage, e.message, e.result, e.code, owner.wds.uncertain, owner.rmnet.uncertain);
    if (owner.wds.has_end_reason || owner.wds.has_verbose_reason)
        jd_log("WDS end reason apn=%s end_known=%u end=%u verbose_known=%u type=%u reason=%u",
               owner.apn, owner.wds.has_end_reason, owner.wds.end_reason,
               owner.wds.has_verbose_reason, owner.wds.verbose_type, owner.wds.verbose_reason);
    if (release()) status = PDP_FAIL_ERROR_UNSPECIFIED;
failed:
    failure = status; response(out, status);
    if (owner.blocked) out->ril.suggestedRetryTime = INT_MAX;
done:
    pthread_mutex_unlock(&mutex); return rc;
}
int jd_setup(const void *data, size_t size, struct jd_call *out)
{ return setup(data, size, out, JD_LEASE_FRAMEWORK); }

int jd_dcm_setup(unsigned profile, unsigned family, struct jd_call *out)
{
    char rat[] = "16", profile_text[4], apn[] = "ims";
    char user[] = "", password[] = "", auth[] = "0", protocol[] = "IPV6";
    const char *args[7] = {rat, profile_text, apn, user, password, auth, protocol};
    if (profile == UINT_MAX) profile = 2; /* DCM's default profile maps to SIM IMS profile2. */
    if (profile != 2 || family != 1) {
        if (out) response(out, PDP_FAIL_SERVICE_OPTION_NOT_SUPPORTED);
        return 0;
    }
    snprintf(profile_text, sizeof(profile_text), "%u", profile);
    return setup(args, sizeof(args), out, JD_LEASE_DCM);
}

int jd_dcm_deactivate(unsigned cid)
{
    int rc = 0;
    if (cid != 1) return -1;
    pthread_mutex_lock(&mutex); initialize();
    /* Do not acknowledge teardown for a CID the DCM did not acquire. */
    if (!owner.dcm_lease || !owner.record || !owner.active) {
        pthread_mutex_unlock(&mutex); return -1;
    }
    owner.dcm_lease = 0;
    if (!has_leases()) {
        rc = release();
        if (!rc) owner.record = 0;
    }
    pthread_mutex_unlock(&mutex);
    return rc;
}

int jd_dcm_cleanup(void)
{
    int rc = 0;
    pthread_mutex_lock(&mutex); initialize();
    if (owner.blocked) rc = -1;
    else if (owner.dcm_lease) {
        owner.dcm_lease = 0;
        if (!has_leases()) {
            rc = release();
            if (!rc) owner.record = 0;
        }
    }
    pthread_mutex_unlock(&mutex);
    return rc;
}

int jd_list(struct jd_call *out, size_t *count)
{
    int rc = 0;
    if (!out || !count) return -1;
    *count = 0;
    pthread_mutex_lock(&mutex); initialize();
    if (observe() < 0) rc = -1;
    else if (owner.record && owner.active) { rc = snapshot(out); if (!rc) *count = 1; }
    pthread_mutex_unlock(&mutex); return rc;
}
int jd_poll(struct jd_call *out, size_t *count)
{
    int changed;
    if (!out || !count) return -1;
    *count = 0;
    pthread_mutex_lock(&mutex); initialize();
    changed = observe();
    if (changed > 0 && owner.record && owner.active) {
        if (snapshot(out)) changed = -1; else *count = 1;
    }
    pthread_mutex_unlock(&mutex); return changed;
}
int jd_deactivate(const void *data, size_t size)
{
    const char *const *p = data; unsigned cid, reason; int rc;
    if (!p || size != 2 * sizeof(*p) || numeric(p[0], 1, &cid) || cid != 1 ||
        numeric(p[1], 1, &reason)) return -1;
    pthread_mutex_lock(&mutex); initialize();
    owner.framework_lease = 0;
    if (has_leases()) rc = 0;
    else {
        rc = release();
        if (!rc) owner.record = 0;
    }
    pthread_mutex_unlock(&mutex); return rc;
}
int jd_shutdown(void)
{
    int rc;
    pthread_mutex_lock(&mutex); initialize();
    owner.framework_lease = owner.dcm_lease = 0;
    if (has_leases()) rc = 0;
    else {
        rc = release();
        if (!rc) owner.record = 0;
    }
    pthread_mutex_unlock(&mutex); return rc;
}
#ifdef JASON_IMS_DONOR
static int stop_local(void)
{
    struct jw_error error;
    struct jrn_state *lane = &owner.local_rmnet;
    if (owner.blocked || owner.local_wds.uncertain || lane->uncertain ||
        jw_stop(&owner.local_wds, &error)) { block(); return -1; }
    if (lane->vnd && jip_set_up(JRN_LOCAL_VIRTUAL, 0)) { block(); return -1; }
    if ((lane->vnd || lane->physical_ep || lane->virtual_ep) && jrn_release(lane)) {
        block(); return -1;
    }
    if (lane->fd >= 0) jrn_close(lane);
    owner.datad_leases = 0;
    memset(&owner.local_runtime, 0, sizeof(owner.local_runtime));
    return owner.active ? 0 : release_base();
}

int jd_datad_acquire(struct jd_modem_link *out)
{
    const char *stage = "validate";
    struct jw_error error = {0,65535,65535};
    unsigned status;
    int rc = -1;
    if (!out) return -1;
    pthread_mutex_lock(&mutex); initialize();
    if (owner.blocked || owner.datad_leases == UINT_MAX) goto done;
    if (owner.datad_leases) {
        if (jw_status(&owner.local_wds, &status, &error) || status != 2) goto done;
    } else {
        if (acquire_base(&stage, &error)) {
            if (owner.lease >= 0 && !owner.blocked) (void)release_base();
            goto failed;
        }
#define STEP(name, operation) do { stage = name; if (operation) goto cleanup; } while (0)
        STEP("local-netlink", jrn_open(&owner.local_rmnet));
        STEP("local-endpoints", jrn_prepare_local(&owner.local_rmnet, &owner.rmnet));
        STEP("local-ipa-mux", jip_register_local(&owner.local_rmnet));
        STEP("local-wds-start", jw_start_modem_link_local(&owner.local_wds, owner.port.endpoint,
                                                        JRN_LOCAL_MUX, &error));
        STEP("local-wds-runtime", jw_read_runtime(&owner.local_wds, &owner.local_runtime, &error));
        STEP("local-address", jrn_bind_ipv6(&owner.local_rmnet, &owner.local_runtime));
        if (!owner.physical_attempted) {
            owner.physical_attempted = 1;
            STEP("physical-up", jip_set_up(JRN_PHYSICAL, 1));
        }
        STEP("local-up", jip_set_up(JRN_LOCAL_VIRTUAL, 1));
        STEP("local-connected", jw_status(&owner.local_wds, &status, &error) || status != 2);
#undef STEP
        jd_log("DPL modem link local ready mux=%u ifname=%s", JRN_LOCAL_MUX, JRN_LOCAL_VIRTUAL);
    }
    owner.datad_leases++;
    strcpy(out->ifname, JRN_LOCAL_VIRTUAL);
    memcpy(out->ipv6, owner.local_runtime.ipv6_address, sizeof(out->ipv6));
    rc = 0;
    goto done;
cleanup:
    (void)stop_local();
failed:
    jd_log("DPL modem link local failed stage=%s message=0x%04x result=%u code=%u",
           stage, error.message, error.result, error.code);
done:
    pthread_mutex_unlock(&mutex);
    return rc;
}

int jd_datad_release(void)
{
    int rc = 0;
    pthread_mutex_lock(&mutex); initialize();
    if (!owner.datad_leases) rc = -1;
    else if (owner.datad_leases == 1) rc = stop_local();
    else owner.datad_leases--;
    pthread_mutex_unlock(&mutex);
    return rc;
}
#endif
int jd_last_failure(void)
{
    int cause; pthread_mutex_lock(&mutex); cause = failure;
    pthread_mutex_unlock(&mutex); return cause;
}
