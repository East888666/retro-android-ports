/* Pie liblog's packed logdw datagram header is 1+2+4+4 bytes.
 * Only bounded text log buffers are bridged; binary event/security/stats
 * records require a decoder and are deliberately not interpreted as text.
 */
#ifndef JASON_LOGD_PACKET_H
#define JASON_LOGD_PACKET_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

struct jason_log_packet {
    unsigned id, priority;
    uint16_t tid;
    uint32_t seconds, nanoseconds;
    const char *tag, *message;
};

static int jason_log_parse(const unsigned char *data, size_t size,
                           struct jason_log_packet *out)
{
    const unsigned char *tag_end, *message_end;
    if (size < 15 || size > 4079) return -1;
    if (data[0] != 0 && data[0] != 1 && data[0] != 3 && data[0] != 4)
        return -1;
    if (data[11] < 2 || data[11] > 7) return -1;
    memcpy(&out->tid, data + 1, 2);
    memcpy(&out->seconds, data + 3, 4);
    memcpy(&out->nanoseconds, data + 7, 4);
    if (out->nanoseconds >= 1000000000U) return -1;
    tag_end = memchr(data + 12, 0, size - 12);
    if (!tag_end || tag_end == data + 12 || tag_end - (data + 12) > 127)
        return -1;
    message_end = memchr(tag_end + 1, 0, size - (size_t)(tag_end + 1 - data));
    if (!message_end || message_end != data + size - 1) return -1;
    out->id = data[0];
    out->priority = data[11];
    out->tag = (const char *)data + 12;
    out->message = (const char *)tag_end + 1;
    return 0;
}
#endif
