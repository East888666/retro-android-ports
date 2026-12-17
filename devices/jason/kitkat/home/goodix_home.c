/* Jason navigation only, using the audited stock ARM64 Goodix HAL.
 * Never enroll, authenticate, enumerate/remove templates or inject keys.
 * Stock gf_fingerprint_device allocates a separate 32-byte callback context.
 */
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static volatile sig_atomic_t stopping;
static void stop(int sig) { (void)sig; stopping = 1; }
static void discard_notification(const void *message) { (void)message; }

static int screen_lit(void)
{
    char text[32], *end;
    long brightness;
    int fd = open("/sys/class/leds/lcd-backlight/brightness", O_RDONLY | O_CLOEXEC);
    ssize_t n;
    if (fd < 0) return -1;
    do { n = read(fd, text, sizeof(text) - 1); } while (n < 0 && errno == EINTR);
    close(fd);
    if (n <= 0) return -1;
    text[n] = 0;
    errno = 0; brightness = strtol(text, &end, 10);
    if (errno || end == text || brightness < 0) return -1;
    while (*end == '\n' || *end == '\r') ++end;
    return *end ? -1 : brightness > 0;
}

int main(int argc, char **argv)
{
    void *library;
    /* Four callback-sized fields, verified against the supplied ARM64 HAL.
     * Ignore notifications; no fingerprint service is registered with Android.
     */
    void (*context[4])(const void *) = {0};
    int (*open_hal)(void *), (*close_hal)(void *);
    int (*key_feature)(void *, unsigned char);
    int (*screen_on)(void *), (*screen_off)(void *);
    int lock, state = -1, result = 1, opened = 0, keys = 0;
    unsigned limit = 0, elapsed = 0;
    struct sigaction action;
    setbuf(stdout, NULL);
    if (argc == 3 && !strcmp(argv[1], "--test-seconds")) {
        char *end;
        unsigned long value;
        errno = 0; value = strtoul(argv[2], &end, 10);
        if (errno || end == argv[2] || *end || value < 1 || value > 300) return 2;
        limit = (unsigned)value;
    } else if (argc != 1) return 2;
    if (getuid() != 1000 || geteuid() != 1000) {
        fputs("requires stock system UID1000\n", stderr); return 1;
    }
    /* Kernel-backed singleton: no stale PID files and no broad killall. */
    lock = open("/data/system/jason-home.lock", O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB)) {
        fputs("cannot acquire Home singleton\n", stderr); return 1;
    }
    memset(&action, 0, sizeof(action)); action.sa_handler = stop;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGTERM, &action, NULL) || sigaction(SIGINT, &action, NULL)) goto out;
    library = dlopen("libgf_hal.so", RTLD_NOW | RTLD_LOCAL);
    if (!library) { fprintf(stderr, "Goodix load: %s\n", dlerror()); goto out; }
#define ENTRY(variable, name) do { *(void **)(&(variable)) = dlsym(library, name); \
    if (!(variable)) { fprintf(stderr, "missing %s\n", name); goto out; } } while (0)
    ENTRY(open_hal, "gf_hal_open"); ENTRY(close_hal, "gf_hal_close");
    ENTRY(key_feature, "gf_hal_enable_key_event_feature");
    ENTRY(screen_on, "gf_hal_screen_on"); ENTRY(screen_off, "gf_hal_screen_off");
    if (open_hal(context)) { fputs("Goodix open failed\n", stderr); goto out; }
    opened = 1;
    for (unsigned i = 0; i < 4; ++i)
        if (!context[i]) context[i] = discard_notification;
    if (key_feature(context, 1)) goto cleanup;
    keys = 1;
    while (!stopping && (!limit || elapsed < limit)) {
        int lit = screen_lit();
        /* Missing/invalid state fails closed; never force the panel on. */
        if (lit < 0) { fputs("backlight state unavailable\n", stderr); goto cleanup; }
        if (lit != state) {
            int error = lit ? screen_on(context) : screen_off(context);
            if (error) { fprintf(stderr, "screen state=%d failed: %d\n", lit, error); goto cleanup; }
            state = lit;
            printf("Home ready screen=%d uid=%u pid=%d\n", state, getuid(), getpid());
        }
        sleep(1); ++elapsed;
    }
    result = 0;
cleanup:
    if (keys && key_feature(context, 0)) result = 1;
    if (opened && close_hal(context)) result = 1;
    printf("Home closed result=%d\n", result);
    /* Vendor worker teardown timing is private; let process exit unmap it. */
out:
    close(lock);
    return result;
}
