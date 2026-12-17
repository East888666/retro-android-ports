/* Real restore parser with remapped files; never set the host clock. */
#include <assert.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>
static char root[1024];
static int calls, deny;
static long restored;
int __android_log_print(int priority, const char *tag, const char *format, ...)
{ (void)priority; (void)tag; (void)format; return 0; }
static const char *mapped(const char *path)
{
    static char buffer[1200];
    snprintf(buffer, sizeof(buffer), "%s/%s", root, strstr(path, "since_epoch") ? "rtc" : "offset");
    return buffer;
}
static int fixture_open(const char *path, int flags) { return open(mapped(path), flags); }
static int fixture_settime(const struct timeval *tv, const struct timezone *tz)
{ (void)tz; ++calls; restored = tv->tv_sec; return deny ? -1 : 0; }
#define open fixture_open
#define settimeofday fixture_settime
#define main restore_main
#include "rtc_restore.c"
#undef main
static void file(const char *name, const char *value)
{
    char path[1200]; snprintf(path, sizeof(path), "%s/%s", root, name);
    unlink(path);
    if (value) { FILE *f = fopen(path, "w"); assert(f); fputs(value, f); fclose(f); }
}
int main(int argc, char **argv)
{
    assert(argc == 2); snprintf(root, sizeof(root), "%s", argv[1]);
    file("rtc", "100\n");
    file("offset", NULL); assert(!restore_main() && !calls);
    file("offset", "-99\n"); assert(!restore_main() && calls == 1 && restored == 1);
    file("offset", "1700000000\n"); assert(!restore_main() && calls == 2 && restored == 1700000100);
    const char *bad[] = { "", "garbage", "12junk\n", "9223372036854775807\n", "-9223372036854775808\n", "2147483647\n", "-100\n" };
    for (size_t i = 0; i < sizeof(bad)/sizeof(bad[0]); ++i) {
        file("offset", bad[i]); assert(restore_main() == 1 && calls == 2);
    }
    file("offset", "1\n"); file("rtc", "-1\n"); assert(restore_main() == 1 && calls == 2);
    file("rtc", "100\n"); deny = 1; assert(restore_main() == 1 && calls == 3);
    file("offset", NULL);
    assert(symlink("rtc", mapped("offset")) == 0);
    assert(restore_main() == 1 && calls == 3);
    puts("PASS real RTC restore: absent/signed/valid offset, corrupt/overflow/range/symlink rejection and clock-write failure; host clock never changed");
    return 0;
}
