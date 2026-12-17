/* Read-only UIM files. Never issue SIM update, PIN, APDU or provisioning writes. */
#include "qmi.h"
#include "sim.h"
#include <string.h>

static int digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static int unhex(const char *s, unsigned char *p, size_t cap)
{
    size_t n;
    if (!s || (n = strlen(s)) % 2 || n / 2 > cap) return -1;
    for (size_t i = 0; i < n / 2; ++i) {
        int a = digit(s[2*i]), b = digit(s[2*i+1]);
        if (a < 0 || b < 0) return -1;
        p[i] = (unsigned char)((a << 4) | b);
    }
    return (int)(n / 2);
}
static int hex(const unsigned char *p, size_t n, char *s, size_t cap)
{
    static const char digits[] = "0123456789ABCDEF";
    if (n > (cap ? (cap - 1) / 2 : 0) || !cap) return -1;
    for (size_t i = 0; i < n; ++i) { s[2*i] = digits[p[i] >> 4]; s[2*i+1] = digits[p[i] & 15]; }
    s[2*n] = 0; return 0;
}
int jr_sim_io(const RIL_SIM_IO_v6 *in, RIL_SIM_IO_Response *out,
              char *text, size_t capacity)
{
    struct jq_reply reply;
    struct jq_sim sim;
    unsigned char path[16], aid[32], request[96], legacy[15] = {0};
    const unsigned char *p, *result, *sw;
    size_t n, rn, sn, used = 0;
    unsigned message;
    int path_size, aid_size;
    if (!in || !out || !text || !capacity) return -1;
    memset(out, 0, sizeof(*out)); text[0] = 0;
    if (in->command != 0xc0 && in->command != 0xb0 && in->command != 0xb2) return -2;
    if (in->data || in->pin2 || in->fileid < 0 || in->fileid > 65535 ||
        in->p1 < 0 || in->p1 > 255 || in->p2 < 0 || in->p2 > 255 ||
        in->p3 < 0 || in->p3 > 4094 || (in->command == 0xb2 && (!in->p1 || in->p2 != 4))) return -1;
    path_size = unhex(in->path, path, sizeof(path));
    if (path_size < 2 || path_size % 2 || path[0] != 0x3f || path[1]) return -1;
    if (jq_query(11, 0x2f, NULL, 0, &reply) || jq_sim_parse(&reply, &sim) ||
        !sim.slot || sim.primary == 0xffff || sim.app_state != 7) return -1;
    if (in->aidPtr && in->aidPtr[0]) {
        aid_size = unhex(in->aidPtr, aid, sizeof(aid));
        if (aid_size < 0 || (unsigned)aid_size != sim.aid_size || memcmp(aid, sim.aid, aid_size)) return -1;
    }
    /* MF-level files use the card session of the actual bound physical slot.
     * Application files use primary GW, never a guessed slot or application. */
    if (path_size == 2 && sim.slot > 2) return -1;
    request[used++] = 1; request[used++] = 2; request[used++] = 0;
    request[used++] = path_size == 2 ? (unsigned char)(5 + sim.slot) : 0;
    request[used++] = 0;
    request[used++] = 2; request[used++] = (unsigned char)(3 + path_size); request[used++] = 0;
    request[used++] = in->fileid & 255; request[used++] = in->fileid >> 8;
    request[used++] = path_size;
    for (int i = 0; i < path_size; i += 2) { request[used++] = path[i+1]; request[used++] = path[i]; }
    message = in->command == 0xc0 ? 0x24 : in->command == 0xb0 ? 0x20 : 0x21;
    if (in->command != 0xc0) {
        unsigned offset = in->command == 0xb0 ? ((unsigned)in->p1 << 8) | in->p2 : (unsigned)in->p1;
        request[used++] = 3; request[used++] = 4; request[used++] = 0;
        request[used++] = offset & 255; request[used++] = offset >> 8;
        request[used++] = in->p3 & 255; request[used++] = in->p3 >> 8;
    }
    if (jq_query_result(11, message, request, used, &reply)) return -1;
    result = jq_tlv(&reply, 2, &rn); sw = jq_tlv(&reply, 0x10, &sn);
    if (!result || rn != 4 || !sw || sn != 2) return -1;
    out->sw1 = sw[0]; out->sw2 = sw[1]; out->simResponse = text;
    if (out->sw1 != 0x90 && out->sw1 != 0x91 && out->sw1 != 0x9e && out->sw1 != 0x9f) return 0;
    if (jq_u16(result)) return -1;
    p = jq_tlv(&reply, 0x11, &n);
    if (!p) return -1;
    if (in->command == 0xc0) {
        /* KitKat IccFileHandler expects TS51.011's legacy15-byte layout,
         * even for USIM. Translate validated real QMI metadata, not FCP. */
        if (n < 26 || n != 26u + jq_u16(p + 24) || jq_u16(p + 2) != (unsigned)in->fileid ||
            p[4] > 2 || (p[4] && (!jq_u16(p + 5) || jq_u16(p + 5) > 255))) return -1;
        legacy[2] = p[1]; legacy[3] = p[0]; legacy[4] = p[3]; legacy[5] = p[2];
        legacy[6] = 4; legacy[11] = 1; legacy[12] = 2;
        legacy[13] = p[4] == 2 ? 1 : p[4] == 1 ? 3 : 0; legacy[14] = p[5];
        return hex(legacy, sizeof(legacy), text, capacity);
    }
    if (n < 2 || n != 2u + jq_u16(p) || jq_u16(p) != (unsigned)in->p3) return -1;
    return hex(p + 2, n - 2, text, capacity);
}
int jr_imsi(const char *aid, char *out, size_t capacity)
{
    RIL_SIM_IO_v6 in;
    RIL_SIM_IO_Response reply;
    char text[32]; unsigned char bytes[16]; size_t used = 0;
    int n, ended = 0;
    if (capacity < 16) return -1;
    memset(&in, 0, sizeof(in)); in.command = 0xb0; in.fileid = 0x6f07;
    in.path = "3F007FFF"; in.p3 = 9; in.aidPtr = (char *)aid;
    if (jr_sim_io(&in, &reply, text, sizeof(text)) || reply.sw1 != 0x90 ||
        (n = unhex(text, bytes, sizeof(bytes))) < 2 || bytes[0] < 4 || bytes[0] > 8 || bytes[0] + 1 != n) return -1;
    for (int i = 3; i < n * 2; ++i) {
        unsigned d = i & 1 ? bytes[i/2] >> 4 : bytes[i/2] & 15;
        if (d == 15) { ended = 1; continue; }
        if (ended || d > 9 || used >= 15) return -1;
        out[used++] = (char)('0' + d);
    }
    if (used < 6) return -1;
    out[used] = 0; return 0;
}
