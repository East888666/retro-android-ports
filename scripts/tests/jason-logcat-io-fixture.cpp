// Host-only syscall wrappers. Never reads a real kernel ring or Android device.
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const int fakeFd = 12345;
static size_t index_ = 0;
static bool lost = false;
static bool fault(const char* name)
{
    const char* v = getenv("JASON_TEST_FAULT");
    return v && !strcmp(v, name);
}
extern "C" {
int __real_open(const char*, int, ...);
int __wrap_open(const char* path, int flags, ...)
{
    if (!strcmp(path, "/dev/kmsg")) {
        fprintf(stderr, "TEST-OPEN-KMSG\n");
        if (fault("open-denied")) { errno = EACCES; return -1; }
        if (flags != (O_RDONLY | O_NONBLOCK)) abort();
        return fakeFd;
    }
    if (!strncmp(path, "/dev/log/", 9)) { errno = EACCES; return -1; }
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args; va_start(args, flags); mode = va_arg(args, int); va_end(args);
    }
    return __real_open(path, flags, mode);
}
int __real_stat(const char*, struct stat*);
int __wrap_stat(const char* path, struct stat* value)
{
    if (!strcmp(path, "/dev/log/main")) {
        if (fault("logger-exists")) { memset(value, 0, sizeof(*value)); return 0; }
        errno = fault("logger-denied") ? EACCES : ENOENT;
        return -1;
    }
    return __real_stat(path, value);
}
ssize_t __real_read(int, void*, size_t);
ssize_t __wrap_read(int fd, void* buffer, size_t len)
{
    if (fd != fakeFd) return __real_read(fd, buffer, len);
    if (fault("overrun") && !lost) { lost = true; errno = EPIPE; return -1; }
    if (fault("read-eio")) { errno = EIO; return -1; }
    char generated[256];
    const char* records[] = {
        "6,1,1000000,-;Kernel[99]: should be skipped\n",
        "14,2,1000001,-;WifiHW[42]: loaded\n",
        "12,3,1000002,-;wpa_supplicant[43]: scan warning\\x0asecond line\n KEY=value\n",
        "11,4,1000003,-;WifiHW[42]: last error\n"
    };
    size_t n;
    const char* record;
    if (index_ < sizeof(records) / sizeof(records[0])) {
        record = records[index_];
        n = strlen(record);
    } else if (index_ < 104) {
        int written = snprintf(generated, sizeof(generated),
                               "14,%lu,%lu,-;WifiHW[42]: padding %080d\n",
                               static_cast<unsigned long>(index_ + 1),
                               static_cast<unsigned long>(1000000 + index_), 7);
        if (written <= 0 || static_cast<size_t>(written) >= sizeof(generated)) abort();
        record = generated;
        n = static_cast<size_t>(written);
    } else {
        errno = EAGAIN;
        return -1;
    }
    ++index_;
    if (len < n) abort();
    memcpy(buffer, record, n);
    return n;
}
off_t __real_lseek(int, off_t, int);
off_t __wrap_lseek(int fd, off_t pos, int whence)
{
    if (fd != fakeFd) return __real_lseek(fd, pos, whence);
    if (pos != 0 || whence != SEEK_SET) abort();
    return 0;
}
int __real_close(int);
int __wrap_close(int fd) { return fd == fakeFd ? 0 : __real_close(fd); }
int __real_poll(struct pollfd*, nfds_t, int);
int __wrap_poll(struct pollfd* p, nfds_t count, int ms)
{
    if (count == 1 && p[0].fd == fakeFd) {
        // Deterministically finish a follow-mode run after it drains the fixture.
        p[0].revents = POLLHUP;
        return 1;
    }
    return __real_poll(p, count, ms);
}
}
