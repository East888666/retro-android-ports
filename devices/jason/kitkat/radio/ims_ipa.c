/* Explicit IPA2.6L one-boot initialization and bounded packet diagnostic.
 * Hardware pipes/mux cache persist until kernel modem teardown/reboot.
 * Software topology, address, routes and WDS remain separately owned. */
#include "rmnet.h"
#include "wds.h"
#include "ims_ipa.h"
#include <cutils/properties.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <net/if.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
struct ipa_ioctl { uint32_t command; unsigned char value[20]; };
static int pipe_bitmap(unsigned *bitmap)
{
    FILE *f = fopen("/sys/kernel/debug/ipa/stats", "r"); char line[128]; int found = 0;
    if (!f) return -1;
    while (fgets(line, sizeof(line), f))
        if (sscanf(line, "con_clnt_bmap=0x%x", bitmap) == 1) ++found;
    fclose(f); return found == 1 ? 0 : -1;
}
static int ex(int fd, unsigned command, unsigned value)
{
    struct ifreq req; struct ipa_ioctl arg;
    memset(&req, 0, sizeof(req)); strcpy(req.ifr_name, JRN_PHYSICAL);
    memset(&arg, 0, sizeof(arg)); arg.command = command; jrn_put32(arg.value, value);
    if (command == 5) {
        const char *name = value == JRN_LOCAL_MUX ? JRN_LOCAL_VIRTUAL : JRN_VIRTUAL;
        memcpy(arg.value + 4, name, strlen(name) + 1);
    }
    req.ifr_data = (void *)&arg;
    return ioctl(fd, 0x89fd, &req);
}
int jip_initialize(const struct jrn_state *s, const struct jdp_port *port)
{
    char state[PROPERTY_VALUE_MAX]; unsigned bitmap, hw = 0;
    FILE *f;
    if (!s->associated || !s->vnd || !s->physical_ep || !s->virtual_ep || s->uncertain ||
        !port->owned || port->endpoint != 1 || port->consumer != 4 || port->producer != 5) return -1;
    f = fopen("/sys/kernel/debug/ipa/hw_type", "r");
    if (!f) return -1;
    int parsed = fscanf(f, "%u", &hw); fclose(f);
    if (parsed != 1 || hw != 6 || pipe_bitmap(&bitmap)) return -1; /* IPA_HW_v2_6L */
    property_get("sys.jason.ims.ipa", state, "");
    if (!strcmp(state, "ready-v1")) {
        if ((bitmap & 0x30) != 0x30) return -1;
        puts("IPA v2.6L: reuse this boot's verified project hardware initialization"); return 0;
    }
    if (*state || (bitmap & 0x30) != 0x10) return -1;
    if (property_set("sys.jason.ims.ipa", "initializing-v1")) return -1;
    puts("IPA v2.6L: initializing persistent-for-this-boot mux1 and pipes4/5");
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) { property_set("sys.jason.ims.ipa", "failed-v1"); return -1; }
    int rc = ex(fd, 5, JRN_MUX) || ex(fd, 6, 10) || ex(fd, 7, 10);
    close(fd);
    if (rc || pipe_bitmap(&bitmap) || (bitmap & 0x30) != 0x30 ||
        property_set("sys.jason.ims.ipa", "ready-v1")) {
        property_set("sys.jason.ims.ipa", "failed-v1"); return -1;
    }
    puts("IPA v2.6L: pipes4/5 readback confirmed; hardware initialization retained until reboot");
    return 0;
}
int jip_register_local(const struct jrn_state *s)
{
    char state[PROPERTY_VALUE_MAX];
    unsigned bitmap;
    if (!s->link_local || !s->vnd || !s->physical_ep || !s->virtual_ep || s->uncertain ||
        !property_get("sys.jason.ims.ipa", state, "") || strcmp(state, "ready-v1") ||
        pipe_bitmap(&bitmap) || (bitmap & 0x30) != 0x30) return -1;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    int rc = ex(fd, 5, JRN_LOCAL_MUX);
    int saved = errno;
    close(fd);
    errno = saved;
    return rc;
}
static int run(const char *program, char *const argv[], int capture_fd)
{
    pid_t pid = fork(); int status;
    if (pid < 0) return -1;
    if (!pid) {
        if (dup2(capture_fd, 1) < 0 || dup2(capture_fd, 2) < 0) _exit(126);
        close(capture_fd); execv(program, argv); _exit(127);
    }
    for (unsigned i = 0; i < 100; ++i) {
        pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid) return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        if (done < 0 && errno != EINTR) return -1;
        struct timespec t = {0,100000000}; nanosleep(&t, NULL);
    }
    kill(pid, SIGKILL); while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return -1;
}
int jip_set_up(const char *name, int up)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0); struct ifreq req;
    if (fd < 0) return -1;
    memset(&req, 0, sizeof(req)); strcpy(req.ifr_name, name);
    int rc = ioctl(fd, SIOCGIFFLAGS, &req);
    if (!rc) {
        if (up) req.ifr_flags |= IFF_UP; else req.ifr_flags &= ~IFF_UP;
        rc = ioctl(fd, SIOCSIFFLAGS, &req);
        if (!rc) {
            rc = ioctl(fd, SIOCGIFFLAGS, &req);
            if (!rc && !!(req.ifr_flags & IFF_UP) != !!up) rc = -1;
        }
    }
    close(fd); return rc;
}
int jip_up(void)
{ return jip_set_up(JRN_PHYSICAL, 1) || jip_set_up(JRN_VIRTUAL, 1) ? -1 : 0; }
int jip_down(void)
{ int a = jip_set_up(JRN_VIRTUAL, 0), b = jip_set_up(JRN_PHYSICAL, 0); return a || b ? -1 : 0; }
int jip_ping(const struct jw_runtime *r)
{
    struct stat st;
    int rc = -1;
    if (!r->pcscf_v6.known || !r->pcscf_v6.value || r->pcscf_v6.value > 20) return -1;
    int capture_fd = open("/data/local/tmp/jason-ims-packet-private.txt",
                          O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (capture_fd < 0) return -1;
    if (fstat(capture_fd, &st) || !S_ISREG(st.st_mode) || st.st_uid || st.st_nlink != 1 ||
        fchmod(capture_fd, 0600) || ftruncate(capture_fd, 0)) goto done;
    if (jip_set_up(JRN_PHYSICAL, 1) || jip_set_up(JRN_VIRTUAL, 1)) goto done;
    unsigned replies = 0;
    for (unsigned i = 0; i < r->pcscf_v6.value && i < 2; ++i) {
        char address[INET6_ADDRSTRLEN], destination[INET6_ADDRSTRLEN + 5];
        if (!inet_ntop(AF_INET6, r->pcscf6_address[i], address, sizeof(address))) goto done;
        snprintf(destination, sizeof(destination), "%s/128", address);
        char *add[] = {"ip", "-6", "route", "add", destination, "dev", JRN_VIRTUAL, "metric", "613", NULL};
        if (run("/system/bin/ip", add, capture_fd)) { printf("IMS packet host-route add failed index=%u\n", i); goto done; }
        char *ping[] = {"ping6", "-I", JRN_VIRTUAL, "-c", "2", "-W", "2", address, NULL};
        int ping_rc = run("/system/bin/ping6", ping, capture_fd);
        printf("IMS P-CSCF IPv6 echo index=%u exit=%d (addresses private)\n", i, ping_rc);
        replies += ping_rc == 0;
        char *del[] = {"ip", "-6", "route", "del", destination, "dev", JRN_VIRTUAL, "metric", "613", NULL};
        if (run("/system/bin/ip", del, capture_fd)) goto done;
    }
    printf("IMS packet destinations answering=%u; ICMP silence alone does not disprove IMS reachability\n", replies);
    rc = 0;
done:
    close(capture_fd); return rc;
}
