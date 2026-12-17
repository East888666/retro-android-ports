/* Exercise the patched functions, retaining real timerfd/epoll scheduling.
 * Clock writes are always mocked: this test never changes the host clock. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/time.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>
#include <vector>

#define ALOGE(...) ((void)0)
#define ALOGW(...) ((void)0)
#define ALOGD(...) ((void)0)
typedef void JNIEnv;
typedef void *jobject;
typedef int jint;
typedef long long jlong;

static int init_failure, fake_change, set_clock_calls, fail_clock;
static int legacy_error = ENOENT, legacy_mode, fail_save, partial_save;
static bool force_wake_fallback;
static struct timeval saved_clock;
static std::vector<int> opened;
static char directory[PATH_MAX];

static const char *remap(const char *path)
{
    static char buffer[PATH_MAX];
    const char *prefix = "/data/system/time/";
    if (!strncmp(path, prefix, strlen(prefix))) {
        snprintf(buffer, sizeof(buffer), "%s/%s", directory, path + strlen(prefix));
        return buffer;
    }
    return path;
}
static int fake_open(const char *path, int flags, ...)
{
    if (!strcmp(path, "/dev/alarm")) {
        if (legacy_mode) return 900;
        errno = legacy_error; return -1;
    }
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args; va_start(args, flags); mode = va_arg(args, int); va_end(args);
    }
    return open(remap(path), flags, mode);
}
static FILE *fake_fopen(const char *path, const char *mode)
{
    if (!strcmp(path, "/sys/class/rtc/rtc0/since_epoch")) {
        FILE *f = tmpfile(); assert(f);
        fputs("100\n", f); rewind(f); return f;
    }
    return fopen(remap(path), mode);
}
static int fake_close(int fd) { return fd == 900 ? 0 : close(fd); }
static int fake_ioctl(int fd, unsigned long, ...) { assert(fd == 900); return legacy_mode == 2 ? -1 : 0; }
static int fake_settimeofday(const struct timeval *tv, const struct timezone *)
{
    ++set_clock_calls;
    if (fail_clock) { errno = EPERM; return -1; }
    if (tv) saved_clock = *tv;
    return 0;
}
static ssize_t fake_write(int fd, const void *p, size_t n)
{
    if (fail_save == 1) { errno = EIO; return -1; }
    if (partial_save == 1) { partial_save = 2; errno = EINTR; return -1; }
    return write(fd, p, partial_save && n > 2 ? 2 : n);
}
static int fake_fsync(int fd) { if (fail_save == 2) { errno = EIO; return -1; } return fsync(fd); }
static int fake_rename(const char *a, const char *b)
{
    if (fail_save == 3) { errno = EACCES; return -1; }
    char source[PATH_MAX]; snprintf(source, sizeof(source), "%s", remap(a));
    return rename(source, remap(b));
}
static int fake_unlink(const char *p) { return unlink(remap(p)); }
static int fake_epoll_create(int count)
{
    if (init_failure == 1) { errno = EMFILE; return -1; }
    int fd = epoll_create(count); if (fd >= 0) opened.push_back(fd); return fd;
}
static int fake_timerfd_create(int clock, int flags)
{
    if (init_failure == 2 && opened.size() == 3) { errno = EMFILE; return -1; }
    if (force_wake_fallback && (clock == CLOCK_REALTIME_ALARM || clock == CLOCK_BOOTTIME_ALARM)) {
        errno = EPERM; return -1;
    }
    int fd = timerfd_create(clock, flags); if (fd >= 0) opened.push_back(fd); return fd;
}
static int fake_epoll_ctl(int epoll, int op, int fd, struct epoll_event *event)
{
    if (init_failure == 3) { errno = EINVAL; return -1; }
    return epoll_ctl(epoll, op, fd, event);
}
static int fake_timerfd_settime(int fd, int flags, const struct itimerspec *s, struct itimerspec *old)
{
    if (init_failure == 4) { errno = EINVAL; return -1; }
    return timerfd_settime(fd, flags, s, old);
}
static int fake_epoll_wait(int epoll, struct epoll_event *events, int count, int timeout)
{
    if (fake_change) { events[0].data.u32 = 4; return 1; }
    return epoll_wait(epoll, events, count, timeout);
}
static ssize_t fake_read(int fd, void *p, size_t count)
{
    if (fake_change) { fake_change = 0; errno = ECANCELED; return -1; }
    return read(fd, p, count);
}

#define open fake_open
#define fopen fake_fopen
#define close fake_close
#define ioctl fake_ioctl
#define settimeofday fake_settimeofday
#define write fake_write
#define fsync fake_fsync
#define rename fake_rename
#define unlink fake_unlink
#pragma GCC poison epoll_create1
#define epoll_create fake_epoll_create
#define timerfd_create fake_timerfd_create
#define epoll_ctl fake_epoll_ctl
#define timerfd_settime fake_timerfd_settime
#define epoll_wait fake_epoll_wait
#define read fake_read
#define ANDROID_ALARM_SET_RTC 0
#include "clock-under-test.inc"
#include "alarm-under-test.inc"
#undef fopen
#undef close
#undef read

static void expect_offset(const char *expected)
{
    FILE *f = fopen(remap("/data/system/time/rtc_offset"), "r"); assert(f);
    char buffer[64]; assert(fgets(buffer, sizeof(buffer), f)); fclose(f);
    assert(!strcmp(buffer, expected));
}
static void verify_closed()
{
    for (size_t i = 0; i < opened.size(); ++i) {
        errno = 0; assert(fcntl(opened[i], F_GETFD) == -1 && errno == EBADF);
    }
    opened.clear();
}
int main(int argc, char **argv)
{
    assert(argc == 2); snprintf(directory, sizeof(directory), "%s", argv[1]);
    assert(setCurrentTimeMillis(0) == -1 && !set_clock_calls);
    assert(setCurrentTimeMillis((int64_t)INT_MAX * 1000) == -1 && !set_clock_calls);
    partial_save = 1;
    assert(setCurrentTimeMillis(1700000123456LL) == 0);
    assert(saved_clock.tv_sec == 1700000123 && saved_clock.tv_usec == 456000);
    expect_offset("1700000023\n");
    for (fail_save = 1; fail_save <= 3; ++fail_save) {
        assert(setCurrentTimeMillis(1700000500000LL) == 0);
        expect_offset("1700000023\n");
    }
    fail_save = 0;
    assert(setCurrentTimeMillis(1000) == 0); expect_offset("-99\n");
    fail_clock = 1;
    assert(setCurrentTimeMillis(2000) == -1); expect_offset("-99\n");
    fail_clock = 0; legacy_error = EACCES;
    int before = set_clock_calls;
    assert(setCurrentTimeMillis(3000) == -1 && set_clock_calls == before);
    legacy_mode = 1;
    assert(setCurrentTimeMillis(4000) == 0 && set_clock_calls == before);
    legacy_mode = 2;
    assert(setCurrentTimeMillis(4000) == -1 && set_clock_calls == before);
    puts("PASS real SystemClock bodies: range, milliseconds, missing-driver fallback, permission/legacy path, signed offset, EINTR/short write, failed write/fsync/rename preserve old offset; host clock never changed");

    for (init_failure = 1; init_failure <= 4; ++init_failure) {
        force_wake_fallback = true;
        assert(android_server_AlarmManagerService_init(NULL, NULL) == -1);
        verify_closed();
        for (int i = 0; i <= kNumAlarms; ++i) assert(sTimerFds[i] == -1);
    }
    init_failure = 0;
    int fd = android_server_AlarmManagerService_init(NULL, NULL); assert(fd >= 0);
    for (int i = 0; i <= kNumAlarms; ++i) {
        assert(fcntl(sTimerFds[i], F_GETFD) & FD_CLOEXEC);
        assert(fcntl(sTimerFds[i], F_GETFL) & O_NONBLOCK);
    }
    struct timespec now; assert(clock_gettime(CLOCK_BOOTTIME, &now) == 0);
    android_server_AlarmManagerService_set(NULL, NULL, fd, 3, now.tv_sec, now.tv_nsec);
    assert(android_server_AlarmManagerService_waitForAlarm(NULL, NULL, fd) & (1 << 3));
    android_server_AlarmManagerService_set(NULL, NULL, fd, 1, 0, 0);
    assert(android_server_AlarmManagerService_waitForAlarm(NULL, NULL, fd) & (1 << 1));
    fake_change = 1;
    assert(android_server_AlarmManagerService_waitForAlarm(NULL, NULL, fd) == (1 << 16));
    struct itimerspec spec;
    assert(timerfd_gettime(sTimerFds[4], &spec) == 0 && spec.it_value.tv_sec > 0);
    android_server_AlarmManagerService_close(NULL, NULL, fd);
    verify_closed();
    puts("PASS real alarm timerfds/epoll: elapsed/realtime/zero deadline, wake-cap fallback, clock-change cancellation/rearm, descriptor flags and init-failure cleanup");
    return 0;
}
