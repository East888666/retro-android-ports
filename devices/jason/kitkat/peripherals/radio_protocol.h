/* Read-only QMI DMS Get Revision (0x0023) over the target MSM IPC router.
 * Transport has no QMUX envelope. Never accept a revision without both a
 * matching successful response and one bounded printable revision TLV.
 */
#ifndef JASON_RADIO_PROTOCOL_H
#define JASON_RADIO_PROTOCOL_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned jason_qmi_u16(const unsigned char *p)
{ return (unsigned)p[0] | ((unsigned)p[1] << 8); }

static int jason_qmi_revision(const unsigned char *p, size_t bytes,
                              unsigned transaction, char *out, size_t capacity)
{
    size_t offset = 7, length = 0, position = 0, i;
    int have_result = 0, have_revision = 0;
    if (capacity) out[0] = 0;
    if (bytes < 7 || p[0] != 2 || jason_qmi_u16(p + 1) != transaction ||
        jason_qmi_u16(p + 3) != 0x23 || jason_qmi_u16(p + 5) != bytes - 7)
        return -1;
    while (offset < bytes) {
        unsigned type, size;
        if (bytes - offset < 3) return -1;
        type = p[offset]; size = jason_qmi_u16(p + offset + 1);
        offset += 3;
        if (size > bytes - offset) return -1;
        if (type == 2) {
            if (have_result++ || size != 4 || jason_qmi_u16(p + offset) ||
                jason_qmi_u16(p + offset + 2)) return -1;
        } else if (type == 1) {
            if (have_revision++ || !size || size >= capacity) return -1;
            for (i = 0; i < size; ++i)
                if (p[offset + i] < 0x20 || p[offset + i] > 0x7e) return -1;
            length = size; position = offset;
        }
        offset += size;
    }
    if (!have_result || !have_revision) return -1;
    memcpy(out, p + position, length);
    out[length] = 0;
    return 0;
}

/* Read the actual registry, never LOOKUP_SERVER: that ioctl can vote for
 * modem on this kernel. Require exactly one modem-node DMS v1 endpoint.
 */
static int jason_dms_endpoint(FILE *table, uint32_t *node_id, uint32_t *port_id)
{
    char line[256];
    unsigned service, instance, node, port, found = 0;
    while (fgets(line, sizeof(line), table)) {
        int end = 0;
        if (!strchr(line, '\n')) return -1;
        if (!strncmp(line, "Service", 7) || !strncmp(line, "-------", 7)) continue;
        if (sscanf(line, "%x |%x |%x |%x | %n", &service, &instance, &node, &port,
                   &end) != 4 || !end || line[end]) return -1;
        if (service == 2 && instance == 1 && node == 0 && port) {
            if (++found != 1) return -1;
            *node_id = node; *port_id = port;
        }
    }
    return !ferror(table) && found == 1 ? 0 : -1;
}
#endif
