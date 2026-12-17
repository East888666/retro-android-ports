/* Bounded manual host DCM service with optional owned rmnet/WDS binding.
 * No init service, default routes, APN/NV writes, SIP registration or
 * fabricated data success. Physical IPA initialization remains separate. */
#include "dcm.h"
#include "rmnet.h"
#include "data_port.h"
#include "ims.h"
#include "ims_control.h"
#include "ims_ipa.h"
#include <cutils/properties.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
struct dcm_addr {
    unsigned short family;
    struct { unsigned char type; struct { uint32_t node, port; } value; } address;
    unsigned char reserved;
};
typedef char dcm_addr_size[sizeof(struct dcm_addr) == 20 ? 1 : -1];
typedef char dcm_addr_offset[offsetof(struct dcm_addr, address.value) == 8 ? 1 : -1];
static volatile sig_atomic_t interrupted;
static void on_signal(int s) { (void)s; interrupted = 1; }
static int ready(void)
{
    const char *names[] = {"sys.jason.ipc.ready", "sys.jason.periph.state",
                           "vendor.peripheral.modem.state"};
    const char *values[] = {"1", "voted", "ONLINE"};
    char value[PROPERTY_VALUE_MAX];
    for (unsigned i = 0; i < 3; ++i) {
        property_get(names[i], value, "");
        if (strcmp(value, values[i])) return 0;
    }
    return 1;
}
/* No LOOKUP_SERVER ioctl: it can vote for modem on this kernel. */
static int registered(unsigned *node_id, unsigned *port_id)
{
    char line[256]; int rc = -1; unsigned count = 0;
    FILE *table = fopen("/sys/kernel/debug/msm_ipc_router/dump_servers", "r");
    if (!table) return -1;
    while (fgets(line, sizeof(line), table)) {
        unsigned service, instance, node, port; int end = 0;
        if (!strchr(line, '\n')) goto done;
        if (!strncmp(line, "Service", 7) || !strncmp(line, "-------", 7)) continue;
        if (sscanf(line, "%x |%x |%x |%x | %n", &service, &instance,
                   &node, &port, &end) != 4 || !end || line[end]) goto done;
        if (service == 0x302) {
            ++count; *node_id = node; *port_id = port;
            if (instance != 1 || !port) goto done;
        }
    }
    if (!ferror(table)) rc = (int)count;
done:
    fclose(table); return rc;
}
static int64_t milliseconds(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return -1;
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static int idle_network(void)
{
    char path[128], value[32];
    DIR *d = opendir("/sys/class/net"); struct dirent *item;
    if (!d) return 0;
    while ((item = readdir(d)))
        if (!strncmp(item->d_name, "rmnet", 5) && strcmp(item->d_name, JRN_PHYSICAL)) {
            closedir(d); return 0;
        }
    closedir(d);
    snprintf(path, sizeof(path), "/sys/class/net/%s/flags", JRN_PHYSICAL);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int ok = fgets(value, sizeof(value), f) != NULL; fclose(f);
    return ok && strtoul(value, NULL, 0) == 0;
}
int main(int argc, char **argv)
{
    struct dcm_addr addr;
    struct sigaction sa;
    struct flock lock;
    struct stat st;
    struct jrn_state rmnet = {.fd = -1};
    struct jdc_control control;
    struct jdp_port data_port;
    struct jw_session session;
    struct jw_runtime runtime;
    struct jw_error data_error;
    struct jic_session ims_control;
    unsigned node = 0, port = 0, requests = 0, replies = 0, refused = 0, dropped = 0;
    unsigned activated = 0, notifications = 0;
    uint64_t services = 0;
    char *end; unsigned long seconds;
    int fd = -1, lock_fd = -1, bound = 0, rc = 1, test_rmnet, test_link, test_bearer;
    int test_data, control_activate, links_owned = 0;
    unsigned control_port = 0;
    int64_t now, deadline, next_sample;
    if (geteuid() || argc != 3 || (strcmp(argv[1], "--test-control") &&
        strcmp(argv[1], "--test-rmnet") && strcmp(argv[1], "--test-link") &&
        strcmp(argv[1], "--test-link-bearer") && strcmp(argv[1], "--test-link-data") &&
        strcmp(argv[1], "--activate"))) return 2;
    test_data = !strcmp(argv[1], "--test-link-data");
    control_activate = !strcmp(argv[1], "--activate");
    test_bearer = test_data || !strcmp(argv[1], "--test-link-bearer");
    test_link = test_bearer || !strcmp(argv[1], "--test-link");
    test_rmnet = test_link || !strcmp(argv[1], "--test-rmnet");
    memset(&control, 0, sizeof(control));
    jic_init(&ims_control);
    memset(&data_port, 0, sizeof(data_port)); data_port.link.fd = -1;
    memset(&session, 0, sizeof(session)); session.link.fd = -1;
    errno = 0; seconds = strtoul(argv[2], &end, 10);
    if (errno || !argv[2][0] || *end || seconds < 1 || seconds > 60) return 2;
    if (control_activate && seconds < 5) return 2;
    setbuf(stdout, NULL);
    if (!ready()) { puts("DCM refused: IPC/provider/modem not ready"); return 1; }
    memset(&sa, 0, sizeof(sa)); sa.sa_handler = on_signal; sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, NULL) || sigaction(SIGTERM, &sa, NULL) || sigaction(SIGHUP, &sa, NULL)) return 1;
    lock_fd = open("/data/local/tmp/jason-ims-bearer.lock", O_CREAT | O_RDWR | O_NOFOLLOW, 0600);
    if (lock_fd < 0) return 1;
    memset(&lock, 0, sizeof(lock)); lock.l_type = F_WRLCK; lock.l_whence = SEEK_SET;
    if (fstat(lock_fd, &st) || !S_ISREG(st.st_mode) || st.st_uid || st.st_nlink != 1 ||
        fcntl(lock_fd, F_SETLK, &lock) || registered(&node, &port) != 0) {
        puts("DCM refused: existing test/service or unavailable registry"); goto done;
    }
    if (test_rmnet) {
        unsigned associated = 9, absent = 0;
        if (!idle_network() || jrn_open(&rmnet) || jrn_inspect(&rmnet, &associated, &absent)) {
            printf("RMNET inspect failed/refused message=%u code=%u errno=%d\n",
                   rmnet.last_message, rmnet.last_code, errno); goto done;
        }
        printf("RMNET before associated=%u vnd31_absent=%u\n", associated, absent);
        if (interrupted || !ready() || jrn_prepare(&rmnet)) {
            printf("RMNET prepare failed/refused message=%u code=%u uncertain=%u\n",
                   rmnet.last_message, rmnet.last_code, rmnet.uncertain); goto done;
        }
        puts("RMNET topology readback confirmed: rmnet_ipa0 <-> rmnet_ims0 mux1; links remain DOWN");
    }
    if (test_bearer) {
        if (interrupted || !ready() || jdp_open(&data_port, &data_error)) {
            puts("LINK DPM open failed/refused"); goto done;
        }
        if (!data_port.raw_ip.known || data_port.raw_ip.value != 2 ||
            !data_port.ul_aggregation.known || data_port.ul_aggregation.value ||
            !data_port.dl_aggregation.known || data_port.dl_aggregation.value) {
            puts("LINK refused: unsupported WDA format"); goto done;
        }
        if (test_data && (interrupted || jdp_qmap(&data_port, &data_error) ||
                         jip_initialize(&rmnet, &data_port))) {
            printf("LINK QMAP/IPA initialization failed/refused message=0x%04x result=%u error=%u errno=%d\n",
                   data_error.message, data_error.result, data_error.code, errno); goto done;
        }
        if (interrupted || !ready() || jw_start_ims(&session, 6, data_port.endpoint, JRN_MUX, &data_error)) {
            puts("LINK WDS start failed/refused"); goto done;
        }
        printf("LINK WDS own call accepted profile=%u family=%u mux=%u\n", session.profile, session.family, JRN_MUX);
        if (interrupted || jw_read_runtime(&session, &runtime, &data_error) || jrn_bind_ipv6(&rmnet, &runtime)) {
            printf("LINK real IPv6 address/local bind failed errno=%d\n", errno); goto done;
        }
        printf("LINK real IPv6 kernel address/local UDP bind confirmed prefix=%u pcscf6_count=%u mtu=%u; "
               "physical link DOWN, packet reachability unverified\n",
               runtime.ipv6_prefix, runtime.pcscf_v6.value, runtime.mtu.value);
        if (test_data) {
            links_owned = 1;
            if (interrupted || jip_ping(&runtime)) { puts("LINK packet diagnostic failed"); goto done; }
        }
        struct ji_status registration; struct ji_pdp_status pdp;
        if (!ji_read(&registration)) printf("LINK IMSA registration=%u\n", registration.registration);
        if (!ji_read_pdp(&pdp)) printf("LINK IMSA PDP connected_known=%u connected=%u\n", pdp.has_connected, pdp.connected);
    }

    fd = socket(27, SOCK_DGRAM, 0);
    if (fd < 0) goto done;
    memset(&addr, 0, sizeof(addr)); addr.family = 27; addr.address.type = 1;
    addr.address.value.node = 0x302; addr.address.value.port = 1;
    /* NAME uses the same two 32-bit fields as ID: service, encoded version.
     * Match CSI registration: major1, instance0 -> wire instance1. */
    if (!ready() || bind(fd, (struct sockaddr *)&addr, sizeof(addr))) {
        printf("DCM bind failed errno=%d\n", errno); goto done;
    }
    bound = 1;
    if (registered(&node, &port) != 1 || node != 1) {
        puts("DCM bind readback failed"); goto done;
    }
    printf("DCM transient service=0x302 instance=1 registered; window=%lu seconds\n", seconds);
    puts(control_activate ? "DCM scope: IMS off/on registration edge; PDP backend remains unsupported" :
         test_link ? "DCM scope: owned topology, peer endpoint storage, explicit BT failure; no PDP success" :
         "DCM scope: modem status/no-BT control only; PDP/data requests return errors");
    if (control_activate && jic_open(&ims_control)) {
        puts("IMS control primary binding/subscription/readback failed"); goto done;
    }
    now = milliseconds(); if (now < 0) goto done;
    deadline = now + (int64_t)seconds * 1000;
    next_sample = now + 5000;
    rc = 0;
    while (!interrupted) {
        struct pollfd pfd = {fd, POLLIN, 0};
        struct dcm_addr sender;
        unsigned char packet[1044], response[128];
        struct iovec iov = {packet, sizeof(packet)};
        struct msghdr msg;
        struct jdc_event event;
        ssize_t size; size_t reply_size; int result;
        now = milliseconds();
        if (now < 0 || !ready()) { rc = 1; break; }
        if (now >= deadline) break;
        if (control_activate) {
            if (jic_poll(&ims_control)) { rc = 1; break; }
            /* Drain DCM startup first; never block its replies waiting on
             * IMSA/IMSS before the modem has discovered the host service. */
            if (!ims_control.attempted && deadline - now <= (int64_t)seconds * 1000 - 1500) {
                if (jic_start(&ims_control)) { rc = 1; break; }
                puts("IMS control SET normal-registration accepted and read back; awaiting real DCM activation");
            }
            if (now >= next_sample) {
                if (jic_sample(&ims_control)) { rc = 1; break; }
                next_sample = now + 5000;
            }
        }
        result = poll(&pfd, 1, deadline - now < 500 ? (int)(deadline - now) : 500);
        if (result < 0 && errno == EINTR) continue;
        if (result < 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) { rc = 1; break; }
        if (!result || !(pfd.revents & POLLIN)) continue;
        memset(&sender, 0, sizeof(sender)); memset(&msg, 0, sizeof(msg));
        msg.msg_name = &sender; msg.msg_namelen = sizeof(sender);
        msg.msg_iov = &iov; msg.msg_iovlen = 1;
        size = recvmsg(fd, &msg, MSG_DONTWAIT);
        if (size < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (size < 0) { rc = 1; break; }
        /* Zero-byte RESUME_TX is not a QMI frame. Only modem node0 may
         * drive this test; local peers cannot forge an activation event. */
        if (!size) continue;
        if (++requests > 64) { puts("DCM rate budget exhausted"); rc = 1; break; }
        if (msg.msg_namelen != sizeof(sender) || sender.family != 27 ||
            sender.address.type != 2 || sender.address.value.node != 0 ||
            !sender.address.value.port || size > 1043 ||
            (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) { ++dropped; continue; }
        if ((test_link || control_activate) && control_port && control_port != sender.address.value.port) { ++dropped; continue; }
        reply_size = (test_link || control_activate) ?
            jdc_control_response(packet, (size_t)size, response, sizeof(response), &event, &control) :
            jdc_response(packet, (size_t)size, response, sizeof(response), &event);
        if (!reply_size) { ++dropped; continue; }
        if ((test_link || control_activate) && !control_port) control_port = sender.address.value.port;
        if (sendto(fd, response, reply_size, MSG_DONTWAIT,
                   (struct sockaddr *)&sender, sizeof(sender)) != (ssize_t)reply_size) {
            printf("DCM reply failed errno=%d\n", errno); rc = 1; break;
        }
        ++replies; refused += !!event.error;
        printf("DCM modem request=0x%04x response_result=%u error=%u\n",
               event.message, !!event.error, event.error);
        if (event.link_address)
            printf("DCM link metadata: family=%u bytes=%u port_present=%u peer_recorded=%u AP_address_assigned=0\n",
                   event.link_family, event.link_bytes, event.link_port_present, event.link_recorded);
        if (event.bt_failure_report) {
            size_t indication = jdc_bt_failure(&control, response, sizeof(response));
            if (!indication || sendto(fd, response, indication, MSG_DONTWAIT,
                       (struct sockaddr *)&sender, sizeof(sender)) != (ssize_t)indication) {
                puts("DCM BT_FAILURE indication send failed"); rc = 1; break;
            }
            puts("DCM Bluetooth subscription accepted; BT_FAILURE=2 indicated (provider unavailable)");
        }
        if (event.app_state)
            printf("DCM app subscription: bt_known=%u bt_requested=%u instance_known=%u "
                   "instance_none=%u instance=%u\n", event.has_bt_request,
                   event.bt_request, event.has_instance, event.instance == UINT32_MAX,
                   event.instance == UINT32_MAX ? 0 : event.instance);
        if (!event.error && event.has_service_mask) {
            ++notifications; services = event.service_mask;
            printf("DCM modem service notification CM=%u UCE=%u\n",
                   !!(services & 1), !!(services & 2));
        }
        if (event.activation) {
            ++activated;
            printf("DCM activation metadata: literal_ims=%u apn_type=%u rat=%u family=%u "
                   "profile_default=%u profile=%u sub_known=%u sub=%u slot_known=%u slot=%u "
                   "instance_known=%u instance=%u\n", event.ims_apn, event.apn_type,
                   event.rat, event.family, event.profile_default,
                   event.profile_default ? 0 : event.profile, event.has_subscription,
                   event.subscription, event.has_slot, event.slot, event.has_instance,
                   event.instance == UINT32_MAX ? 0 : event.instance);

        }
    }
    if (control_activate && !interrupted && !rc) {
        if (jic_sample(&ims_control)) rc = 1;
        else if (!activated) rc = 3; /* accepted SET is not a DCM activation */
    }
done:
    if (control_activate) {
        if (jic_restore(&ims_control)) {
            puts("IMS control restore failed; IMS enable state requires read-only inspection");
            rc = 1;
        }
        jic_close(&ims_control);
    }
    if (fd >= 0) close(fd);
    if (bound) {
        int count = registered(&node, &port);
        printf("DCM own socket closed; service absent=%u\n", count == 0);
        if (count != 0) rc = 1;
    }
    if (session.link.fd >= 0 || session.handle) {
        int result = jw_stop(&session, &data_error);
        printf("LINK WDS own-call stop=%s result=%u error=%u\n",
               result ? "failed" : "confirmed", data_error.result, data_error.code);
        if (result) rc = 1;
    }
    if (session.uncertain || data_port.uncertain) {
        (void)property_set("sys.jason.radio.data", "uncertain");
        puts("LINK unresolved WDS/DPM operation: retain data topology/mapping; inspect/reboot before retry");
        if (lock_fd >= 0) close(lock_fd);
        return 1;
    }
    if (links_owned) {
        int result = jip_down();
        printf("LINK own interface flags restored DOWN=%u (IPA pipes/mux retained this boot)\n", !result);
        if (result) rc = 1;
    }
    if (data_port.link.fd >= 0 || data_port.owned) {
        int result = jdp_close(&data_port, &data_error);
        printf("LINK DPM own-port close=%s result=%u error=%u\n",
               result ? "failed" : "confirmed", data_error.result, data_error.code);
        if (result) rc = 1;
        if (test_data) printf("LINK WDA original format restore confirmed=%u\n", !data_port.restore_format);
    }
    if (rmnet.fd >= 0) {
        if (rmnet.associated || rmnet.vnd || rmnet.physical_ep || rmnet.virtual_ep || rmnet.uncertain) {
            int result = jrn_release(&rmnet);
            printf("RMNET own-topology cleanup=%s message=%u code=%u uncertain=%u\n",
                   result ? "failed" : "confirmed", rmnet.last_message, rmnet.last_code, rmnet.uncertain);
            if (result) rc = 1;
        }
        jrn_close(&rmnet);
    }
    printf("DCM summary requests=%u replies=%u refused=%u dropped=%u "
           "activation_requests=%u service_notifications=%u\n",
           requests, replies, refused, dropped, activated, notifications);
    if (lock_fd >= 0) close(lock_fd);
    return rc;
}
