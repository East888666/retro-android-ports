/* Exercise the native KitKat jason gralloc wrapper, independently of EGL/SF.
 * --alloc-only: 256x256 allocation and CPU lock/write/unlock/readback.
 * Default: measured fb0 geometry, CPU patterns, then framebuffer post.
 * A successful post is not proof of visible scanout: watch the actual panel.
 */
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <dlfcn.h>
#include <cutils/properties.h>
#include <hardware/hardware.h>
#include <hardware/gralloc.h>
#include <hardware/fb.h>

/* The paired gralloc.c selects these slots using the same read-only property.
 * Copy pointers rather than calling the AOSP free slot on a MIUI device: that
 * slot is MIUI's seven-argument alloc, while its free occupies AOSP's dump.
 */
typedef int (*alloc_fn)(alloc_device_t *, int, int, int, int,
                        buffer_handle_t *, int *);
typedef int (*free_fn)(alloc_device_t *, buffer_handle_t);
typedef char arm32_only[sizeof(void *) == 4 ? 1 : -1];
typedef char alloc_slot[offsetof(alloc_device_t, alloc) == 0x40 ? 1 : -1];
typedef char free_slot[offsetof(alloc_device_t, free) == 0x44 ? 1 : -1];
typedef char dump_slot[offsetof(alloc_device_t, dump) == 0x48 ? 1 : -1];
typedef char function_pointer_size[sizeof(alloc_fn) == 4 && sizeof(free_fn) == 4 ? 1 : -1];

static volatile sig_atomic_t interrupted;
static const char *patterns[] = { "red", "green", "blue", "white", "black", "checker" };

static void on_signal(int sig)
{
    interrupted = sig;
}

static int fail(const char *stage, int rc)
{
    fprintf(stderr, "FAIL %s: rc=%d (%s)\n", stage, rc,
            rc < 0 && rc > -4096 ? strerror(-rc) : "nonzero HAL status");
    return 1;
}

static int number(const char *text, int min, int max)
{
    char *end;
    errno = 0;
    long n = strtol(text, &end, 10);
    if (errno || end == text || *end || n < min || n > max)
        return -1;
    return (int)n;
}

static void usage(const char *name)
{
    printf("Usage: %s [--alloc-only] [--cycles 1..5] [--hold-ms 100..3000]\n"
           "Default: 2 cycles of red/green/blue/white/black/checker, 1000 ms each.\n"
           "--alloc-only uses 256x256 and never opens/posts fb0.\n"
           "Panel may blank when the test closes fb0; no partition writes.\n", name);
}

static void show_property(const char *name)
{
    char value[PROPERTY_VALUE_MAX];
    property_get(name, value, "");
    printf("%s=%s\n", name, *value ? value : "<unset>");
}

static int panel_guard(void)
{
    static const char *services[] = {
        "init.svc.surfaceflinger", "init.svc.bootanim", "init.svc.fbpresentd"
    };
    char value[PROPERTY_VALUE_MAX];
    for (unsigned i = 0; i < sizeof(services) / sizeof(services[0]); i++) {
        property_get(services[i], value, "");
        printf("%s=%s\n", services[i], *value ? value : "<unset>");
        if (*value && strcmp(value, "stopped")) {
            fprintf(stderr, "REFUSED: %s is not stopped; release the display first.\n", services[i]);
            return -EBUSY;
        }
    }
    property_get("persist.gralloc.fb_commit", value, "0");
    if (strcmp(value, "0")) {
        fprintf(stderr, "REFUSED: persist.gralloc.fb_commit must be 0 for the copy-path test.\n");
        return -EINVAL;
    }
    property_get("debug.jason.fb_pan", value, "0");
    if (strcmp(value, "0") && strcmp(value, "1"))
        return -EINVAL;
    printf("Selected copy-path commit: %s\n",
           !strcmp(value, "1") ? "FBIOPAN_DISPLAY" : "FBIOPUT_VSCREENINFO");
    return 0;
}

/* HAL_PIXEL_FORMAT_RGBA_8888 byte order; this target is little-endian ARM32. */
static uint32_t pixel(int pattern, int x, int y, int frame)
{
    static const uint32_t solid[] = {
        0xff0000ffu, 0xff00ff00u, 0xffff0000u, 0xffffffffu, 0xff000000u
    };
    if (pattern < 5)
        return solid[pattern];
    return ((x / 64 + y / 64 + frame) & 1) ? 0xffffffffu : 0xff000000u;
}

static int write_pattern(const gralloc_module_t *module, buffer_handle_t buffer,
                         int w, int h, int stride, int pattern, int frame)
{
    void *address = NULL;
    printf("STEP lock-write frame=%d pattern=%s\n", frame + 1, patterns[pattern]);
    int rc = module->lock(module, buffer, GRALLOC_USAGE_SW_WRITE_OFTEN,
                          0, 0, w, h, &address);
    if (rc)
        return fail("lock-write", rc);
    if (!address) {
        module->unlock(module, buffer);
        return fail("lock-write NULL address", -EFAULT);
    }
    for (int y = 0; y < h; y++) {
        uint32_t *row = (uint32_t *)address + (size_t)y * stride;
        for (int x = 0; x < w; x++)
            row[x] = pixel(pattern, x, y, frame);
    }
    rc = module->unlock(module, buffer);
    return rc ? fail("unlock-write", rc) : 0;
}

static int read_pattern(const gralloc_module_t *module, buffer_handle_t buffer,
                        int w, int h, int stride, int pattern, int frame)
{
    void *address = NULL;
    printf("STEP lock-read frame=%d\n", frame + 1);
    int rc = module->lock(module, buffer, GRALLOC_USAGE_SW_READ_OFTEN,
                          0, 0, w, h, &address);
    if (rc)
        return fail("lock-read", rc);
    int mismatch = address == NULL;
    if (address) {
        const int xs[] = { 0, w / 2, w - 1 };
        const int ys[] = { 0, h / 2, h - 1 };
        for (int i = 0; i < 3; i++) {
            uint32_t got = ((const uint32_t *)address)[(size_t)ys[i] * stride + xs[i]];
            uint32_t want = pixel(pattern, xs[i], ys[i], frame);
            if (got != want) {
                fprintf(stderr, "READBACK (%d,%d): got=%08x expected=%08x\n",
                        xs[i], ys[i], got, want);
                mismatch = 1;
            }
        }
    }
    rc = module->unlock(module, buffer);
    if (rc)
        return fail("unlock-read", rc);
    return mismatch ? fail("CPU pixel readback", -EIO) : 0;
}

static void hold(int ms)
{
    struct timespec delay = { ms / 1000, (ms % 1000) * 1000000L };
    while (!interrupted && nanosleep(&delay, &delay) < 0 && errno == EINTR) {}
}

int main(int argc, char **argv)
{
    int alloc_only = 0, cycles = 2, hold_ms = 1000;
    int result = 1, rc, w = 256, h = 256, stride = 0, posted = 0;
    const hw_module_t *base = NULL;
    const gralloc_module_t *module = NULL;
    alloc_device_t *allocator = NULL;
    framebuffer_device_t *fb = NULL;
    buffer_handle_t buffer = NULL;
    alloc_fn allocate = NULL;
    free_fn release = NULL;
    char miui[PROPERTY_VALUE_MAX];
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--help")) {
            usage(argv[0]);
            return 0;
        } else if (!strcmp(argv[i], "--alloc-only")) {
            alloc_only = 1;
        } else if (!strcmp(argv[i], "--cycles") && i + 1 < argc) {
            cycles = number(argv[++i], 1, 5);
        } else if (!strcmp(argv[i], "--hold-ms") && i + 1 < argc) {
            hold_ms = number(argv[++i], 100, 3000);
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    if (cycles < 0 || hold_ms < 0) {
        usage(argv[0]);
        return 2;
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    printf("jason-fbtest: %s, ARM32 native gralloc, no EGL\n",
           alloc_only ? "allocator-only" : "PANEL TEST");
    show_property("ro.hardware");
    show_property("ro.hardware.gralloc");
    show_property("ro.miui.ui.version.name");
    show_property("persist.gralloc.fb_commit");
    show_property("debug.jason.fb_pan");
    if (!alloc_only && (rc = panel_guard()))
        return fail("panel guard", rc);

    printf("STEP hw_get_module(gralloc)\n");
    rc = hw_get_module(GRALLOC_HARDWARE_MODULE_ID, &base);
    if (rc || !base)
        return fail("hw_get_module(gralloc)", rc ? rc : -ENODEV);
    Dl_info info;
    memset(&info, 0, sizeof(info));
    dladdr(base, &info);
    printf("HAL name=%s path=%s api=0x%x\n", base->name ? base->name : "<null>",
           info.dli_fname ? info.dli_fname : "<unknown>", base->module_api_version);
    if (!base->name || strcmp(base->name,
            "jason: Pie SDM660 QTI gralloc1 through libhyb (experimental)") ||
        !base->methods || !base->methods->open ||
        base->module_api_version != GRALLOC_MODULE_API_VERSION_0_2) {
        fprintf(stderr, "REFUSED: selected HAL is not the paired jason KitKat wrapper.\n");
        return fail("HAL identity", -EINVAL);
    }
    module = (const gralloc_module_t *)base;
    if (!module->lock || !module->unlock)
        return fail("HAL lock/unlock callbacks", -ENOSYS);
    printf("STEP gralloc_open(gpu0)\n");
    rc = gralloc_open(base, &allocator);
    if (rc || !allocator) {
        fail("gralloc_open(gpu0)", rc ? rc : -ENODEV);
        goto done;
    }
    property_get("ro.miui.ui.version.name", miui, "");
    size_t alloc_offset = *miui ? 0x44 : 0x40;
    size_t free_offset = *miui ? 0x48 : 0x44;
    memcpy(&allocate, (const char *)allocator + alloc_offset, sizeof(allocate));
    memcpy(&release, (const char *)allocator + free_offset, sizeof(release));
    printf("Allocator ABI=%s alloc@0x%x free@0x%x\n", *miui ? "MIUI V5" : "AOSP KitKat",
           (unsigned)alloc_offset, (unsigned)free_offset);
    if (!allocate || !release) {
        fail("allocator callbacks", -ENOSYS);
        goto done;
    }
    if (!alloc_only) {
        printf("STEP framebuffer_open(fb0) [unblanks panel]\n");
        rc = framebuffer_open(base, &fb);
        if (rc || !fb) {
            fail("framebuffer_open(fb0)", rc ? rc : -ENODEV);
            goto done;
        }
        printf("fb0 width=%u height=%u stride=%d format=%d buffers=%d fps=%.1f\n",
               fb->width, fb->height, fb->stride, fb->format, fb->numFramebuffers, fb->fps);
        if (!fb->width || !fb->height || fb->width > 8192 || fb->height > 8192 ||
            fb->format != HAL_PIXEL_FORMAT_RGBA_8888 || !fb->post) {
            fail("framebuffer geometry/format/post", -EINVAL);
            goto done;
        }
        w = (int)fb->width;
        h = (int)fb->height;
    }
    int usage_flags = GRALLOC_USAGE_SW_WRITE_OFTEN | GRALLOC_USAGE_SW_READ_OFTEN;
    if (!alloc_only)
        usage_flags |= GRALLOC_USAGE_HW_FB;
    printf("STEP alloc %dx%d RGBA8888 usage=0x%x\n", w, h, usage_flags);
    rc = allocate(allocator, w, h, HAL_PIXEL_FORMAT_RGBA_8888, usage_flags, &buffer, &stride);
    if (rc || !buffer) {
        fail("alloc", rc ? rc : -ENOMEM);
        goto done;
    }
    printf("Allocated handle=%p stride=%d pixels\n", (const void *)buffer, stride);
    if (stride < w || stride > 32768 || (size_t)stride > SIZE_MAX / 4 / (size_t)h) {
        fail("allocated stride", -EINVAL);
        goto done;
    }
    printf("Sequence: red -> green -> blue -> white -> black -> checker (%d cycles).\n", cycles);
    if (!alloc_only)
        printf("WATCH THE PHONE: API success alone does not establish visible scanout.\n");
    for (int frame = 0; frame < cycles * 6 && !interrupted; frame++) {
        int pattern = frame % 6;
        if (write_pattern(module, buffer, w, h, stride, pattern, frame) ||
            read_pattern(module, buffer, w, h, stride, pattern, frame))
            goto done;
        printf("CPU readback OK frame=%d pattern=%s\n", frame + 1, patterns[pattern]);
        if (!alloc_only) {
            printf("STEP post frame=%d pattern=%s\n", frame + 1, patterns[pattern]);
            rc = fb->post(fb, buffer); /* always unlocked before post */
            if (rc) {
                fail("framebuffer post", rc);
                goto done;
            }
            posted++;
            printf("POST OK frame=%d pattern=%s\n", frame + 1, patterns[pattern]);
            hold(hold_ms);
        }
    }
    if (interrupted) {
        printf("Interrupted by signal %d; cleaning up.\n", (int)interrupted);
        result = 128 + interrupted;
    } else {
        result = 0;
    }
done:
    /* The paired non-atomic wrapper synchronously copies to fb0 on post;
     * closing fb0 before releasing the test buffer leaves no posted ION use.
     */
    if (fb) {
        rc = framebuffer_close(fb);
        if (rc) result = fail("framebuffer_close", rc);
    }
    if (buffer && release) {
        rc = release(allocator, buffer);
        if (rc) result = fail("free", rc);
    }
    if (allocator) {
        rc = gralloc_close(allocator);
        if (rc) result = fail("gralloc_close", rc);
    }
    if (!result) {
        if (alloc_only)
            printf("PASS allocator/CPU readback only; no display opened or posted.\n");
        else
            printf("PASS API calls: %d posts. Confirm visible changing colours separately.\n", posted);
    }
    return result;
}
