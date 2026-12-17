/* Read the MSM IPC debugfs registry without opening/querying an IPC socket.
 * LOOKUP_SERVER calls msm_ipc_load_default_node() in jason-p-oss; even a
 * lookup can vote for modem. getsockname is unsupported on this kernel.
 * RMT service 14 comes from the pinned rmt_storage QMI service descriptor;
 * PD mapper service 64 is in its descriptor; TFTP 4096/instance 1 is
 * initialized at pinned tftp_server 0xf150. The actual PD mapper registers
 * instance 0x101 (version 1, instance 1), verified on-device 2026-12-05;
 * RMT and the required TFTP endpoint register instance 1. Local node is 1 in the UAPI's
 * matching ipc_router_private.h. No QMI transaction or modem vote is sent.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int jason_ipc_storage_table(FILE *table)
{
    char line[256];
    int end;
    unsigned service, instance, node, port, found = 0;
    while (fgets(line, sizeof(line), table)) {
        if (!strchr(line, '\n')) return 1;
        if (!strncmp(line, "Service", 7) || !strncmp(line, "-------", 7)) continue;
        end = 0;
        if (sscanf(line, "%x |%x |%x |%x | %n", &service, &instance,
                   &node, &port, &end) != 4 || !end || line[end]) return 1;
        if (node != 1 || !port) continue;
        if (service == 14 && instance == 1) found |= 1;
        if (service == 4096 && instance == 1) found |= 2;
        if (service == 64 && instance == 0x101) found |= 4;
    }
    if (ferror(table) || found != 7) {
        fprintf(stderr, "MSM IPC storage/PD providers missing (mask=0x%x need=0x7)\n", found);
        return 1;
    }
    return 0;
}

int jason_ipc_storage_ready(void)
{
    int result;
    FILE *table = fopen("/sys/kernel/debug/msm_ipc_router/dump_servers", "r");
    if (!table) { perror("MSM IPC debugfs registry"); return 1; }
    result = jason_ipc_storage_table(table);
    fclose(table);
    return result;
}

int jason_storage_paths_ready(void)
{
    static const struct { const char *name, *node; } partitions[] = {
        {"modemst1", "mmcblk0p45"}, {"modemst2", "mmcblk0p46"},
        {"fsg", "mmcblk0p44"}, {"fsc", "mmcblk0p2"},
        {"persist", "mmcblk0p61"}
    };
    unsigned i;
    char path[160], node[96], name[32];
    struct stat alias, actual;
    FILE *f;
    for (i = 0; i < sizeof(partitions) / sizeof(partitions[0]); ++i) {
        snprintf(path, sizeof(path), "/dev/block/bootdevice/by-name/%s", partitions[i].name);
        snprintf(node, sizeof(node), "/dev/block/%s", partitions[i].node);
        if (stat(path, &alias) || stat(node, &actual) || !S_ISBLK(alias.st_mode)
                || !S_ISBLK(actual.st_mode) || alias.st_rdev != actual.st_rdev) {
            fprintf(stderr, "unverified partition alias: %s -> %s\n", path, node);
            return 1;
        }
    }
    if (stat("/dev/uio0", &actual) || !S_ISCHR(actual.st_mode)) return 1;
    f = fopen("/sys/class/uio/uio0/name", "r");
    if (!f) return 1;
    name[0] = 0;
    if (!fgets(name, sizeof(name), f)) name[0] = 0;
    fclose(f);
    if (strcmp(name, "rmtfs\n") && strcmp(name, "rmtfs")) return 1;
    puts("measured Jason storage aliases and rmtfs UIO verified");
    return 0;
}
