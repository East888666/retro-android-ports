/* Jason-only adapter for the existing liblog kmsg fallback. C++98. */
#ifndef JASON_KMSG_PARSER_H
#define JASON_KMSG_PARSER_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <limits.h>

namespace jason_kmsg {

// KitKat bionic hides C99 limit macros in C++ unless __STDC_LIMIT_MACROS
// was defined before the first stdint.h include (often in platform headers).
// Use a typed C++98 constant instead of relying on include order or flags.
static const int32_t kInt32Max = 2147483647;

struct Record {
    unsigned priority;  // Android priority; original V/D are both returned as D.
    int32_t pid;
    uint64_t usec;
    char* tag;
    char* message;
};

static bool number(const char* begin, const char* end, uint64_t max, uint64_t* out)
{
    if (begin == end) return false;
    uint64_t value = 0;
    for (const char* p = begin; p != end; ++p) {
        if (*p < '0' || *p > '9') return false;
        unsigned digit = *p - '0';
        if (digit > max || value > (max - digit) / 10) return false;
        value = value * 10 + digit;
    }
    *out = value;
    return true;
}

static int hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Mutates a single read(2) record. The caller reserves one extra byte.
// Ignore kernel records and the dictionary following the first literal LF.
static bool parse(char* data, size_t len, Record* out)
{
    if (!len || memchr(data, '\0', len)) return false;
    data[len] = '\0';
    char* semi = strchr(data, ';');
    if (!semi) return false;
    char* comma1 = static_cast<char*>(memchr(data, ',', semi - data));
    if (!comma1) return false;
    char* comma2 = static_cast<char*>(memchr(comma1 + 1, ',', semi - comma1 - 1));
    if (!comma2) return false;
    char* comma3 = static_cast<char*>(memchr(comma2 + 1, ',', semi - comma2 - 1));
    if (!comma3 || comma3 + 1 == semi) return false;
    uint64_t priority, sequence, usec;
    if (!number(data, comma1, 191, &priority) ||
        !number(comma1 + 1, comma2, ~uint64_t(0), &sequence) ||
        !number(comma2 + 1, comma3, uint64_t(0x7fffffffffffffffLL), &usec))
        return false;
    // /dev/kmsg defaults userspace writes to LOG_USER (facility 1).
    // Kernel messages are facility 0, even if they resemble Tag[pid].
    if ((priority >> 3) != 1) return false;
    char* text = semi + 1;
    char* end = strchr(text, '\n');
    if (!end) end = data + len;
    char* dest = text;
    for (char* p = text; p < end; ++p) {
        if (*p == '\\' && end - p >= 4 && p[1] == 'x' &&
            hex(p[2]) >= 0 && hex(p[3]) >= 0) {
            char c = static_cast<char>((hex(p[2]) << 4) | hex(p[3]));
            if (!c) return false;
            *dest++ = c;
            p += 3;
        } else {
            *dest++ = *p;
        }
    }
    *dest = '\0';
    char* close = strstr(text, "]: ");
    if (!close || close == text) return false;
    char* open = close;
    while (open > text && *open != '[') --open;
    if (open == text || *open != '[') return false;
    uint64_t pid;
    if (!number(open + 1, close, kInt32Max, &pid) || pid == 0) return false;
    for (char* p = text; p != open; ++p)
        if (static_cast<unsigned char>(*p) < 32) return false;
    *open = '\0';
    out->tag = text;
    out->message = close + 3;
    out->pid = static_cast<int32_t>(pid);
    out->usec = usec;
    switch (priority & 7) {
        case 0: case 1: case 2: out->priority = 7; break; // fatal
        case 3: out->priority = 6; break;
        case 4: out->priority = 5; break;
        case 5: case 6: out->priority = 4; break;
        default: out->priority = 3; break;
    }
    return true;
}

} // namespace jason_kmsg
#endif
