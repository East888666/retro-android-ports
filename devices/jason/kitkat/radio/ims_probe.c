/* Manual diagnostic. No RIL socket/event loop, config setters or identities. */
#include "ims.h"
#include "imss.h"
#include "pdc.h"
#include "nas.h"
#include "wds.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void show(const char *name, const struct jis_flag *flag)
{ printf(" %s=", name); if (flag->known) printf("%u", flag->value); else printf("unknown"); }
int main(int argc, char **argv)
{
    struct ji_status registration;
    struct ji_pdp_status pdp;
    struct ji_diag ims_diag;
    struct jis_status settings;
    struct jis_error error;
    struct jp_pdc_selected pdc;
    struct jw_snapshot wds;
    struct jw_error wds_error;
    struct jn_ims_pref nas_pref;
    struct jn_lte_service lte;
    int failed = 0;
    if (argc != 2 || strcmp(argv[1], "--read-only") || geteuid()) return 2;
    setbuf(stdout, NULL);
    if (ji_read(&registration)) { puts("IMSA status=unavailable"); failed = 1; }
    else printf("IMSA registration=%u registration_error_known=%u registration_error=%u "
                "registration_network_known=%u registration_network=%u "
                "sms_known=%u sms=%u voice_known=%u voice=%u\n",
                registration.registration, registration.has_registration_error,
                registration.registration_error_code, registration.has_registration_network,
                registration.registration_network, registration.has_sms, registration.sms,
                registration.has_voice, registration.voice);
    if (jn_read_ims_pref(&nas_pref)) {
        puts("NAS IMS_PREF query=unavailable"); failed = 1;
    } else if (!nas_pref.known) {
        puts("NAS IMS_PREF query=ok known=0");
    } else {
        printf("NAS IMS_PREF query=ok known=1 sys_mode=%u voice=%u sms=%u\n",
               nas_pref.sys_mode, (unsigned)!!(nas_pref.call_types & 1),
               (unsigned)!!(nas_pref.call_types & 2));
    }
    if (jn_read_lte_service(&lte)) {
        puts("NAS LTE_SERVICE query=unavailable");
    } else {
        printf("NAS LTE_SERVICE query=ok status=%d true_status=%d ims_voice_support=%d voice_domain=%d\n",
               lte.status, lte.true_status, lte.ims_voice_support, lte.voice_domain);
    }
    if (jis_read(&settings, &error)) {
        printf("IMSS status=unavailable message=0x%04x result=%u error=%u\n",
               error.message, error.result, error.code); failed = 1;
    } else {
        printf("IMSS"); show("ims", &settings.ims); show("volte", &settings.volte);
        show("sms", &settings.sms); show("mobile_data", &settings.mobile_data);
        show("wifi_calling", &settings.wifi_calling); puts("");
        if (settings.network_service_mask_known)
            printf("IMSS network_service_mask=0x%llx\n",
                   (unsigned long long)settings.network_service_mask);
        else
            puts("IMSS network_service_mask=unknown");
    }
    {
        int pdc_rc = jp_read_selected_config(&pdc);
        if (pdc_rc < 0) {
            printf("PDC software_selected_query=unavailable stage=%s transport=%s errno=%d\n",
                   jp_pdc_failure_name(pdc.failure), jq_failure_name(pdc.transport_failure),
                   pdc.system_error);
        } else if (pdc_rc > 0) {
            printf("PDC software_selected_query=error stage=%s transport=%s errno=%d qmi_result=%u qmi_error=%u indication_result=%u\n",
                   jp_pdc_failure_name(pdc.failure), jq_failure_name(pdc.transport_failure),
                   pdc.system_error, pdc.qmi_result, pdc.qmi_error, pdc.indication_result);
        } else {
            printf("PDC software_selected_query=ok indication_result=%u active_known=%u active_id=",
                   pdc.indication_result, pdc.active_known);
            for (size_t i = 0; i < pdc.active_size; ++i) printf("%02x", pdc.active_id[i]);
            printf(" pending_known=%u pending_id=", pdc.pending_known);
            for (size_t i = 0; i < pdc.pending_size; ++i) printf("%02x", pdc.pending_id[i]);
            puts("");
        }
        printf("PDC indication_diagnostics received=%u token_mismatch=%u last_token_known=%u last_token=%08x\n",
               pdc.pdc_indications_seen, pdc.token_mismatches,
               pdc.last_token_known, pdc.last_token);
    }
    if (ji_read_pdp(&pdp)) { puts("IMSA PDP status=unavailable"); failed = 1; }
    else printf("IMSA PDP connected_known=%u connected=%u error_known=%u error=%u\n",
                pdp.has_connected, pdp.connected, pdp.has_error, pdp.error);
    if (ji_read_diag(&ims_diag)) {
        puts("IMSA diagnostics=unavailable"); failed = 1;
    } else {
        printf("IMSA active_query=%s result=%u error=%u primary_known=%u primary=%u\n",
               ims_diag.active_query_ok ? "ok" : "error",
               ims_diag.active_result, ims_diag.active_error,
               ims_diag.active_primary_known, ims_diag.active_primary);
        printf("IMSA block_query=%s result=%u error=%u\n",
               ims_diag.block_query_ok ? "ok" : "error",
               ims_diag.block_result, ims_diag.block_error);
        if (ims_diag.block_query_ok && !ims_diag.block_result && !ims_diag.block_error) {
            printf("IMSA WWAN block_known=%u mask=%llu pdp_type=%u pdp_reason=%u reg_reason=%u\n",
                   ims_diag.wwan_known, (unsigned long long)ims_diag.wwan_mask,
                   ims_diag.wwan_pdp_type, ims_diag.wwan_pdp_reason, ims_diag.wwan_reg_reason);
            printf("IMSA WLAN block_known=%u mask=%llu pdp_type=%u pdp_reason=%u reg_reason=%u\n",
                   ims_diag.wlan_known, (unsigned long long)ims_diag.wlan_mask,
                   ims_diag.wlan_pdp_type, ims_diag.wlan_pdp_reason, ims_diag.wlan_reg_reason);
        }
    }
    if (jw_read(&wds, &wds_error)) {
        printf("WDS status=unavailable message=0x%04x result=%u error=%u\n",
               wds_error.message, wds_error.result, wds_error.code); failed = 1;
    } else {
        printf("WDS primary=%u profiles=%u\n", wds.subscription, wds.count);
        for (unsigned i = 0; i < wds.count; ++i) {
            const struct jw_profile *p = &wds.profiles[i];
            printf("WDS profile=%u ims_apn_known=%u ims_apn=%u pdp_known=%u pdp=%u "
                   "disabled_known=%u disabled=%u pcscf_pco_known=%u pcscf_pco=%u "
                   "im_cn_known=%u im_cn=%u apn_mask_known=%u ims_mask=%u\n",
                   p->index, p->ims_apn.known, p->ims_apn.value, p->pdp_type.known,
                   p->pdp_type.value, p->disabled.known, p->disabled.value,
                   p->pcscf_pco.known, p->pcscf_pco.value, p->im_cn.known, p->im_cn.value,
                   p->has_apn_mask, (unsigned)!!(p->apn_mask & 2));
        }
    }
    puts("Diagnostic only: no IMS enable/config write, call or SMS submission.");
    return failed;
}
