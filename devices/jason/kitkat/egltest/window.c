/* Bounded diagnostic ANativeWindow for the verified jason CPU-copy backend.
 * Keep this independent of libui's private C++ ABI and incomplete KitKat
 * FramebufferNativeWindow callbacks. No changes to the production EGL shim.
 */
#include "window.h"
#include <cutils/properties.h>
#include <dlfcn.h>
#include <hardware/fb.h>
#include <hardware/gralloc.h>
#include <pthread.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#define MAX_BUFFERS 8
#define CONSUMER_USAGE (GRALLOC_USAGE_HW_FB | GRALLOC_USAGE_SW_READ_OFTEN)
typedef int (*alloc_fn)(alloc_device_t *, int, int, int, int, buffer_handle_t *, int *);
typedef int (*free_fn)(alloc_device_t *, buffer_handle_t);
typedef char arm32_slots[sizeof(void *) == 4 &&
    offsetof(alloc_device_t, alloc) == 0x40 &&
    offsetof(alloc_device_t, free) == 0x44 ? 1 : -1];

struct test_buffer {
    ANativeWindowBuffer_t native;
    volatile int refs;
    int dequeued;
};

struct test_window {
    ANativeWindow native; /* first: native callbacks can recover this object */
    volatile int refs;
    pthread_mutex_t mutex;
    framebuffer_device_t *fb;
    alloc_device_t *allocator;
    alloc_fn allocate;
    free_fn release;
    struct test_buffer buffers[MAX_BUFFERS];
    int count, head, usage, connected, posts, cancels, fatal;
};

static void win_inc(android_native_base_t *b)
{
    __sync_add_and_fetch(&((struct test_window *)b)->refs, 1);
}
static void win_dec(android_native_base_t *b)
{
    __sync_sub_and_fetch(&((struct test_window *)b)->refs, 1);
}
static void buf_inc(android_native_base_t *b)
{
    __sync_add_and_fetch(&((struct test_buffer *)b)->refs, 1);
}
static void buf_dec(android_native_base_t *b)
{
    __sync_sub_and_fetch(&((struct test_buffer *)b)->refs, 1);
}

/* Ownership of any fence transfers here, even on errors. A failed wait is
 * sticky: do not recycle or free possibly in-flight GPU storage in cleanup.
 */
static int consume_fence(int fd)
{
    if (fd == -1) return 0;
    if (fd < -1) return -EINVAL;
    int rc = sync_wait(fd, 5000);
    int error = rc ? -errno : 0;
    close(fd);
    return error;
}

static struct test_buffer *find_buffer(struct test_window *w, ANativeWindowBuffer_t *b)
{
    for (int i = 0; i < MAX_BUFFERS; i++)
        if (&w->buffers[i].native == b && b->handle) return &w->buffers[i];
    return NULL;
}

static int dequeue(ANativeWindow *n, ANativeWindowBuffer_t **out, int *fence)
{
    struct test_window *w = (struct test_window *)n;
    int rc = -EWOULDBLOCK, owned = 0;
    if (!out || !fence) return -EINVAL;
    *out = NULL;
    *fence = -1; /* the consumer copies synchronously before recycling */
    pthread_mutex_lock(&w->mutex);
    if (w->fatal) { rc = w->fatal; goto done; }
    if (!w->connected) { rc = -ENOTCONN; goto done; }
    for (int i = 0; i < w->count; i++) owned += w->buffers[i].dequeued;
    /* Initial pool setup may dequeue every buffer, then cancel one. After
     * the first queue, retain the advertised one undequeued buffer. */
    if (owned >= w->count - (w->posts ? 1 : 0)) goto done;
    for (int step = 0; step < w->count; step++) {
        int index = (w->head + step) % w->count;
        struct test_buffer *b = &w->buffers[index];
        if (b->dequeued) continue;
        if (!b->native.handle) {
            int stride = 0;
            buffer_handle_t handle = NULL;
            printf("WINDOW alloc slot=%d %ux%u usage=0x%x\n", index,
                   w->fb->width, w->fb->height, w->usage);
            rc = w->allocate(w->allocator, w->fb->width, w->fb->height,
                             HAL_PIXEL_FORMAT_RGBA_8888, w->usage, &handle, &stride);
            /* Keep any returned handle reachable for conservative cleanup. */
            b->native.handle = handle;
            if (rc || !handle || stride < (int)w->fb->width || stride > 32768) {
                rc = rc ? rc : -EINVAL;
                w->fatal = rc;
                goto done;
            }
            b->native.stride = stride;
            b->native.usage = w->usage;
        }
        b->dequeued = 1;
        w->head = (index + 1) % w->count;
        *out = &b->native;
        rc = 0;
        printf("WINDOW dequeue slot=%d stride=%d\n", index, b->native.stride);
        break;
    }
done:
    pthread_mutex_unlock(&w->mutex);
    if (rc) fprintf(stderr, "WINDOW dequeue rc=%d\n", rc);
    return rc;
}

static int complete(ANativeWindow *n, ANativeWindowBuffer_t *b, int fence, int post)
{
    struct test_window *w = (struct test_window *)n;
    int rc = consume_fence(fence);
    pthread_mutex_lock(&w->mutex);
    struct test_buffer *slot = find_buffer(w, b);
    if (!rc && (!slot || !slot->dequeued)) rc = -EINVAL;
    if (!rc && w->fatal) rc = w->fatal;
    if (!rc && post) {
        printf("WINDOW post begin next=%d\n", w->posts + 1);
        rc = w->fb->post(w->fb, b->handle);
    }
    if (!rc) {
        slot->dequeued = 0;
        if (post) w->posts++; else w->cancels++;
    } else {
        w->fatal = rc;
    }
    printf("WINDOW %s rc=%d posts=%d cancels=%d\n", post ? "queue" : "cancel",
           rc, w->posts, w->cancels);
    pthread_mutex_unlock(&w->mutex);
    return rc;
}
static int queue(ANativeWindow *n, ANativeWindowBuffer_t *b, int fence)
{ return complete(n, b, fence, 1); }
static int cancel(ANativeWindow *n, ANativeWindowBuffer_t *b, int fence)
{ return complete(n, b, fence, 0); }
static int dequeue_old(ANativeWindow *n, ANativeWindowBuffer_t **b)
{ int fence; return dequeue(n, b, &fence); }
static int queue_old(ANativeWindow *n, ANativeWindowBuffer_t *b)
{ return queue(n, b, -1); }
static int cancel_old(ANativeWindow *n, ANativeWindowBuffer_t *b)
{ return cancel(n, b, -1); }
static int lock_old(ANativeWindow *n, ANativeWindowBuffer_t *b)
{
    struct test_window *w = (struct test_window *)n;
    pthread_mutex_lock(&w->mutex);
    struct test_buffer *slot = find_buffer(w, b);
    int rc = slot && slot->dequeued ? 0 : -EINVAL;
    pthread_mutex_unlock(&w->mutex);
    return rc;
}
static int interval(ANativeWindow *n, int value)
{
    struct test_window *w = (struct test_window *)n;
    return w->fb->setSwapInterval ? w->fb->setSwapInterval(w->fb, value) : -ENOSYS;
}

static int query(const ANativeWindow *n, int what, int *value)
{
    const struct test_window *w = (const struct test_window *)n;
    if (!value) return -EINVAL;
    *value = 0;
    switch (what) {
    case NATIVE_WINDOW_WIDTH: case NATIVE_WINDOW_DEFAULT_WIDTH:
        *value = w->fb->width; break;
    case NATIVE_WINDOW_HEIGHT: case NATIVE_WINDOW_DEFAULT_HEIGHT:
        *value = w->fb->height; break;
    case NATIVE_WINDOW_FORMAT: *value = HAL_PIXEL_FORMAT_RGBA_8888; break;
    case NATIVE_WINDOW_MIN_UNDEQUEUED_BUFFERS: *value = 1; break;
    case NATIVE_WINDOW_CONCRETE_TYPE: *value = NATIVE_WINDOW_FRAMEBUFFER; break;
    case NATIVE_WINDOW_CONSUMER_USAGE_BITS: *value = CONSUMER_USAGE; break;
    case NATIVE_WINDOW_QUEUES_TO_WINDOW_COMPOSER:
    case NATIVE_WINDOW_TRANSFORM_HINT:
    case NATIVE_WINDOW_CONSUMER_RUNNING_BEHIND: break;
    default:
        fprintf(stderr, "WINDOW unsupported query=%d\n", what);
        return -EINVAL;
    }
    return 0;
}

static int dimensions(struct test_window *w, int width, int height)
{
    return ((!width && !height) ||
            (width == (int)w->fb->width && height == (int)w->fb->height)) ? 0 : -EINVAL;
}
static int format(int value)
{ return !value || value == HAL_PIXEL_FORMAT_RGBA_8888 ? 0 : -EINVAL; }

static int perform(ANativeWindow *n, int op, ...)
{
    struct test_window *w = (struct test_window *)n;
    int rc = 0, allocated = 0;
    va_list ap;
    va_start(ap, op);
    pthread_mutex_lock(&w->mutex);
    for (int i = 0; i < MAX_BUFFERS; i++) allocated += w->buffers[i].native.handle != NULL;
    switch (op) {
    case NATIVE_WINDOW_SET_USAGE: {
        int requested = va_arg(ap, int);
        int usage = requested | CONSUMER_USAGE | GRALLOC_USAGE_HW_RENDER;
        printf("WINDOW usage requested=0x%x effective=0x%x\n", requested, usage);
        if (requested & GRALLOC_USAGE_PROTECTED) rc = -EINVAL;
        else if (allocated && usage != w->usage) rc = -EBUSY;
        else w->usage = usage;
        break;
    }
    case NATIVE_WINDOW_SET_BUFFER_COUNT: {
        size_t count = va_arg(ap, size_t);
        if (count < 2 || count > MAX_BUFFERS) rc = -EINVAL;
        else if (allocated && count != (size_t)w->count) rc = -EBUSY;
        else w->count = count;
        break;
    }
    case NATIVE_WINDOW_SET_BUFFERS_GEOMETRY: {
        int width = va_arg(ap, int), height = va_arg(ap, int), f = va_arg(ap, int);
        rc = dimensions(w, width, height);
        if (!rc) rc = format(f);
        break;
    }
    case NATIVE_WINDOW_SET_BUFFERS_DIMENSIONS:
    case NATIVE_WINDOW_SET_BUFFERS_USER_DIMENSIONS: {
        int width = va_arg(ap, int), height = va_arg(ap, int);
        rc = dimensions(w, width, height);
        break;
    }
    case NATIVE_WINDOW_SET_BUFFERS_FORMAT: rc = format(va_arg(ap, int)); break;
    case NATIVE_WINDOW_SET_CROP:
    case NATIVE_WINDOW_SET_POST_TRANSFORM_CROP: {
        const android_native_rect_t *r = va_arg(ap, const android_native_rect_t *);
        if (r && (r->left || r->top || r->right != (int)w->fb->width ||
                  r->bottom != (int)w->fb->height)) rc = -EINVAL;
        break;
    }
    case NATIVE_WINDOW_SET_BUFFERS_TRANSFORM:
        rc = va_arg(ap, int) ? -EINVAL : 0; break;
    case NATIVE_WINDOW_SET_SCALING_MODE: {
        int mode = va_arg(ap, int);
        /* Buffer size equals display size, so these modes are identical. */
        if (mode < 0 || mode > NATIVE_WINDOW_SCALING_MODE_NO_SCALE_CROP) rc = -EINVAL;
        break;
    }
    case NATIVE_WINDOW_SET_BUFFERS_TIMESTAMP:
        (void)va_arg(ap, int64_t); /* synchronous consumer has no scheduled presentation */
        break;
    case NATIVE_WINDOW_API_CONNECT: {
        int api = va_arg(ap, int);
        if (api != NATIVE_WINDOW_API_EGL) rc = -EINVAL;
        else if (w->connected) rc = -EBUSY;
        else w->connected = 1;
        break;
    }
    case NATIVE_WINDOW_API_DISCONNECT: {
        int api = va_arg(ap, int);
        if (api != NATIVE_WINDOW_API_EGL || !w->connected) rc = -EINVAL;
        else w->connected = 0;
        break;
    }
    case NATIVE_WINDOW_CONNECT: case NATIVE_WINDOW_DISCONNECT:
        /* Deprecated KitKat connect/disconnect are specified as no-ops. */
        (void)va_arg(ap, int); break;
    default: rc = -ENOSYS;
    }
    pthread_mutex_unlock(&w->mutex);
    va_end(ap);
    printf("WINDOW perform op=%d rc=%d\n", op, rc);
    return rc;
}

ANativeWindow *jason_test_window_open(void)
{
    static const char *services[] = {
        "init.svc.surfaceflinger", "init.svc.bootanim", "init.svc.fbpresentd"
    };
    char value[PROPERTY_VALUE_MAX];
    const hw_module_t *base = NULL;
    for (unsigned i = 0; i < sizeof(services) / sizeof(*services); i++) {
        property_get(services[i], value, "");
        printf("%s=%s\n", services[i], *value ? value : "<unset>");
        if (*value && strcmp(value, "stopped")) return NULL;
    }
    property_get("persist.gralloc.fb_commit", value, "0");
    if (strcmp(value, "0")) { fprintf(stderr, "REFUSED atomic backend\n"); return NULL; }
    property_get("debug.jason.fb_pan", value, "0");
    if (strcmp(value, "0")) { fprintf(stderr, "REFUSED: select verified PUT backend (fb_pan=0)\n"); return NULL; }
    int rc = hw_get_module(GRALLOC_HARDWARE_MODULE_ID, &base);
    if (rc || !base) { fprintf(stderr, "FAIL hw_get_module rc=%d\n", rc); return NULL; }
    Dl_info info;
    memset(&info, 0, sizeof(info));
    dladdr(base, &info);
    printf("HAL name=%s path=%s api=0x%x\n", base->name ? base->name : "<null>",
           info.dli_fname ? info.dli_fname : "<unknown>", base->module_api_version);
    if (!base->name || strcmp(base->name,
            "jason: Pie SDM660 QTI gralloc1 through libhyb (experimental)") ||
        base->module_api_version != GRALLOC_MODULE_API_VERSION_0_2 ||
        !base->methods || !base->methods->open) return NULL;

    struct test_window *w = calloc(1, sizeof(*w));
    if (!w) return NULL;
    w->refs = 1; /* main retains ownership until after EGL teardown */
    w->count = 3;
    w->usage = CONSUMER_USAGE | GRALLOC_USAGE_HW_RENDER;
    rc = pthread_mutex_init(&w->mutex, NULL);
    if (rc) { free(w); return NULL; }
    rc = gralloc_open(base, &w->allocator);
    if (rc || !w->allocator) goto fail;
    property_get("ro.miui.ui.version.name", value, "");
    size_t a = *value ? 0x44 : 0x40, f = *value ? 0x48 : 0x44;
    memcpy(&w->allocate, (char *)w->allocator + a, sizeof(w->allocate));
    memcpy(&w->release, (char *)w->allocator + f, sizeof(w->release));
    printf("Allocator ABI=%s alloc@0x%x free@0x%x\n", *value ? "MIUI V5" : "AOSP KitKat",
           (unsigned)a, (unsigned)f);
    if (!w->allocate || !w->release) goto fail;
    printf("STEP framebuffer_open [unblanks panel]\n");
    rc = framebuffer_open(base, &w->fb);
    if (rc || !w->fb) goto fail;
    if (!w->fb->width || !w->fb->height || w->fb->width > 8192 || w->fb->height > 8192 ||
        w->fb->format != HAL_PIXEL_FORMAT_RGBA_8888 || !w->fb->post) goto fail;
    ANativeWindow initial = {
        .common = { .magic = ANDROID_NATIVE_WINDOW_MAGIC, .version = sizeof(ANativeWindow),
                    .incRef = win_inc, .decRef = win_dec },
        .flags = w->fb->flags, .minSwapInterval = w->fb->minSwapInterval,
        .maxSwapInterval = w->fb->maxSwapInterval, .xdpi = w->fb->xdpi, .ydpi = w->fb->ydpi,
        .setSwapInterval = interval, .dequeueBuffer_DEPRECATED = dequeue_old,
        .lockBuffer_DEPRECATED = lock_old, .queueBuffer_DEPRECATED = queue_old,
        .query = query, .perform = perform, .cancelBuffer_DEPRECATED = cancel_old,
        .dequeueBuffer = dequeue, .queueBuffer = queue, .cancelBuffer = cancel
    };
    memcpy(&w->native, &initial, sizeof(initial));
    for (int i = 0; i < MAX_BUFFERS; i++) {
        struct test_buffer *b = &w->buffers[i];
        b->refs = 1;
        b->native.common.magic = ANDROID_NATIVE_BUFFER_MAGIC;
        b->native.common.version = sizeof(ANativeWindowBuffer_t);
        b->native.common.incRef = buf_inc;
        b->native.common.decRef = buf_dec;
        b->native.width = w->fb->width;
        b->native.height = w->fb->height;
        b->native.format = HAL_PIXEL_FORMAT_RGBA_8888;
    }
    printf("WINDOW ready %ux%u RGBA8888, synchronous PUT copy, pool=%d\n",
           w->fb->width, w->fb->height, w->count);
    return &w->native;
fail:
    fprintf(stderr, "FAIL window setup rc=%d\n", rc);
    if (w->fb) framebuffer_close(w->fb);
    if (w->allocator) gralloc_close(w->allocator);
    pthread_mutex_destroy(&w->mutex);
    free(w);
    return NULL;
}

int jason_test_window_close(ANativeWindow *n, int expected_posts)
{
    struct test_window *w = (struct test_window *)n;
    int rc = 0, held = w->refs != 1;
    printf("WINDOW cleanup posts=%d expected=%d cancels=%d refs=%d fatal=%d\n",
           w->posts, expected_posts, w->cancels, w->refs, w->fatal);
    for (int i = 0; i < MAX_BUFFERS; i++) {
        struct test_buffer *b = &w->buffers[i];
        if (b->refs != 1 || b->dequeued) {
            fprintf(stderr, "WINDOW retained slot=%d refs=%d dequeued=%d\n", i, b->refs, b->dequeued);
            held = 1;
        }
    }
    if (held || w->fatal) {
        fprintf(stderr, "FAIL cleanup: retain GPU storage until process exit\n");
        return -EBUSY;
    }
    if (w->posts != expected_posts) rc = -EIO;
    for (int i = 0; i < MAX_BUFFERS; i++) {
        if (w->buffers[i].native.handle) {
            int e = w->release(w->allocator, w->buffers[i].native.handle);
            if (e) rc = e;
        }
    }
    int e = gralloc_close(w->allocator);
    if (e) rc = e;
    e = framebuffer_close(w->fb); /* may blank panel */
    if (e) rc = e;
    pthread_mutex_destroy(&w->mutex);
    free(w);
    return rc;
}
