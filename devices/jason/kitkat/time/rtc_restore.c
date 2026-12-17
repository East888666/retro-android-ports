/* Restore the user's wall clock from the real RTC plus a saved signed
 * offset. Never write the hardware RTC, invent a date, or touch userdata
 * contents outside /data/system/time. Run synchronously from data-ready
 * before releasing zygote; no saved offset is a normal first boot. */
#define LOG_TAG "jason-rtc"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>
#include <cutils/log.h>

static int read_seconds(const char *path, long long *value)
{
    char data[64], *end;
    size_t used = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -errno;
    for (;;) {
        ssize_t n = read(fd, data + used, sizeof(data) - 1 - used);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { int e = -errno; close(fd); return e; }
        if (!n) break;
        used += n;
        if (used == sizeof(data) - 1) { close(fd); return -EOVERFLOW; }
    }
    close(fd);
    data[used] = 0;
    errno = 0;
    *value = strtoll(data, &end, 10);
    if (end == data || errno == ERANGE) return -EINVAL;
    while (isspace((unsigned char)*end)) ++end;
    return *end || (size_t)(end - data) != used ? -EINVAL : 0;
}

int main(void)
{
    long long offset, rtc;
    struct timeval tv;
    int r = read_seconds("/data/system/time/rtc_offset", &offset);
    if (r == -ENOENT) {
        ALOGI("no saved offset; waiting for user/network time");
        return 0;
    }
    if (r) {
        ALOGE("invalid/unreadable saved RTC offset: %d", r);
        return 1;
    }
    r = read_seconds("/sys/class/rtc/rtc0/since_epoch", &rtc);
    /* Match KitKat's 32-bit SystemClock range; test subtraction before
     * adding the signed offset so corrupt LLONG_MIN/MAX cannot wrap. */
    if (r || rtc < 0 || rtc >= INT_MAX ||
        offset < 1 - rtc || offset > (INT_MAX - 1LL) - rtc) {
        ALOGE("invalid RTC/offset combination; clock left unchanged");
        return 1;
    }
    tv.tv_sec = (time_t)(rtc + offset);
    tv.tv_usec = 0;
    if (settimeofday(&tv, NULL)) {
        ALOGE("restore clock failed: %s", strerror(errno));
        return 1;
    }
    ALOGI("restored wall clock %lld from RTC %lld + offset %lld",
          (long long)tv.tv_sec, rtc, offset);
    return 0;
}
