/* Manual bounded WDS IMS-profile or modem link-local test. */
#include "wds.h"
#include "data_port.h"
#include <cutils/properties.h>
#include <fcntl.h>
#include <dirent.h>
#include "ims.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static volatile sig_atomic_t interrupted;
static void on_signal(int signal) { (void)signal; interrupted = 1; }
int main(int argc, char **argv)
{
    struct jw_session session = {.link = {.fd = -1}};
    struct jw_error error;
    struct jdp_port port;
    struct flock lock;
    struct sigaction sa;
    unsigned long seconds;
    char *end;
    unsigned family;
    int stopped, port_stopped, lock_fd, modem_link_local, start_failed;
    char owner[PROPERTY_VALUE_MAX];
    struct timespec now = {0,0};
    time_t deadline, next_sample = 0;
    if (geteuid() || argc != 4) return 2;
    modem_link_local = !strcmp(argv[1], "--test-modem-link-local");
    if (!modem_link_local && strcmp(argv[1], "--test-ims-bearer")) return 2;
    if (strcmp(argv[2], "6") && (modem_link_local || strcmp(argv[2], "4"))) return 2;
    errno = 0; seconds = strtoul(argv[3], &end, 10);
    if (errno || !argv[3][0] || *end || seconds < 1 || seconds > 60) return 2;
    family = (unsigned)(argv[2][0] - '0');
    memset(&sa, 0, sizeof(sa)); sa.sa_handler = on_signal; sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, NULL) || sigaction(SIGTERM, &sa, NULL) ||
        sigaction(SIGHUP, &sa, NULL)) return 1;
    lock_fd = open("/data/local/tmp/jason-ims-bearer.lock", O_CREAT | O_RDWR | O_NOFOLLOW, 0600);
    if (lock_fd < 0) return 1;
    memset(&lock, 0, sizeof(lock)); lock.l_type = F_WRLCK; lock.l_whence = SEEK_SET;
    if (fcntl(lock_fd, F_SETLK, &lock)) { close(lock_fd); return 1; }
    if (property_get("sys.jason.radio.data", owner, "")) {
        puts("WDS test refused: data owner state is still set");
        close(lock_fd); return 1;
    }
    /* A pre-existing virtual rmnet link belongs to another network stack. */
    DIR *nets = opendir("/sys/class/net");
    struct dirent *item;
    if (!nets) { close(lock_fd); return 1; }
    while ((item = readdir(nets))) {
        if (!strncmp(item->d_name, "rmnet", 5) && strcmp(item->d_name, "rmnet_ipa0")) {
            closedir(nets); close(lock_fd); return 1;
        }
    }
    closedir(nets);
    setbuf(stdout, NULL);
    printf("WDS transient test: IPv%u, sample window=%lu seconds, mode=%s\n",
           family, seconds, modem_link_local ? "modem-link-local" : "ims-profile");
    if (jdp_open(&port, &error)) {
        printf("DPM open=failed/refused message=0x%04x result=%u error=%u\n",
               error.message, error.result, error.code);
        close(lock_fd); return 1;
    }
    printf("DPM open=confirmed endpoint=%u consumer=%u producer=%u raw_ip_known=%u raw_ip=%u "
           "ul_known=%u ul=%u dl_known=%u dl=%u\n", port.endpoint, port.consumer, port.producer,
           port.raw_ip.known, port.raw_ip.value, port.ul_aggregation.known, port.ul_aggregation.value,
           port.dl_aggregation.known, port.dl_aggregation.value);
    if (interrupted) {
        port_stopped = jdp_close(&port, &error);
        printf("DPM cancelled; own-port close=%s\n", port_stopped ? "failed" : "confirmed");
        close(lock_fd); return port_stopped ? 1 : 0;
    }
    printf("WDS control-only mux=1; Linux interface/routing and modem DCM are not configured\n");
    if (modem_link_local)
        start_failed = jw_start_modem_link_local(&session, port.endpoint, 1, &error);
    else
        start_failed = jw_start_ims(&session, family, port.endpoint, 1, &error);
    if (start_failed) {
        printf("WDS start=failed message=0x%04x result=%u error=%u "
               "end_known=%u end=%u verbose_known=%u verbose_type=%u verbose_reason=%u\n",
               error.message, error.result, error.code, session.has_end_reason, session.end_reason,
               session.has_verbose_reason, session.verbose_type, session.verbose_reason);
        if (session.uncertain) {
            (void)property_set("sys.jason.radio.data", "uncertain");
            puts("WDS START unresolved; retain DPM mapping, inspect/reboot before another test");
            close(lock_fd); return 1;
        }
        port_stopped = jdp_close(&port, &error);
        printf("DPM own-port close=%s result=%u error=%u\n", port_stopped ? "failed" : "confirmed", error.result, error.code);
        close(lock_fd); return 1;
    }
    printf("WDS start=accepted profile=%u family=%u (not proof of IMS registration or usable IP)\n",
           session.profile, session.family);
    if (clock_gettime(CLOCK_MONOTONIC, &now)) interrupted = 1;
    deadline = now.tv_sec + (time_t)seconds;
    while (!interrupted && !clock_gettime(CLOCK_MONOTONIC, &now) && now.tv_sec < deadline) {
        if (now.tv_sec >= next_sample) {
            struct ji_status registration;
            struct ji_pdp_status pdp;
            struct jw_runtime runtime;
            next_sample = now.tv_sec + 5;
            if (!jw_read_runtime(&session, &runtime, &error))
                printf("WDS runtime family_known=%u family=%u ipv6_known=%u ipv6_present=%u "
                       "ipv6_link_local=%u pcscf4_known=%u pcscf4_count=%u pcscf6_known=%u "
                       "pcscf6_count=%u mtu_known=%u mtu=%u\n",
                       runtime.family.known, runtime.family.value, runtime.ipv6.known, runtime.ipv6.value,
                       (unsigned)(runtime.ipv6.value && runtime.ipv6_address[0] == 0xfe &&
                                  (runtime.ipv6_address[1] & 0xc0) == 0x80),
                       runtime.pcscf_v4.known, runtime.pcscf_v4.value,
                       runtime.pcscf_v6.known, runtime.pcscf_v6.value, runtime.mtu.known, runtime.mtu.value);
            else printf("WDS runtime=unavailable result=%u error=%u\n", error.result, error.code);
            if (modem_link_local) {
                unsigned state;
                if (!jw_status(&session, &state, &error)) printf("WDS packet status=%u\n", state);
                else printf("WDS packet status unavailable result=%u error=%u\n",
                            error.result, error.code);
            }
            if (!ji_read(&registration)) printf("IMSA registration=%u\n", registration.registration);
            if (!ji_read_pdp(&pdp)) printf("IMSA PDP connected_known=%u connected=%u\n", pdp.has_connected, pdp.connected);
        }
        sleep(1);
    }
    stopped = jw_stop(&session, &error);
    printf("WDS own-call stop=%s message=0x%04x result=%u error=%u\n",
           stopped ? "failed" : "confirmed", error.message, error.result, error.code);
    if (session.uncertain) {
        (void)property_set("sys.jason.radio.data", "uncertain");
        puts("WDS STOP unresolved; retain DPM mapping, inspect/reboot before another test");
        close(lock_fd); return 1;
    }
    port_stopped = jdp_close(&port, &error);
    printf("DPM own-port close=%s result=%u error=%u\n", port_stopped ? "failed" : "confirmed", error.result, error.code);
    close(lock_fd); return stopped || port_stopped ? 1 : 0;
}
