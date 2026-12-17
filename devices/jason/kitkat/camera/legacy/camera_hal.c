#define LOG_TAG "JasonCamera"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <android/log.h>
#include <hardware/camera.h>
#include <hardware/gralloc.h>
#include "backend.h"
#include "image.h"

#define WIDTH JASON_CAMERA_WIDTH
#define HEIGHT JASON_CAMERA_HEIGHT
#define PREVIEW_USAGE (GRALLOC_USAGE_SW_WRITE_OFTEN | GRALLOC_USAGE_HW_TEXTURE)
/* KitKat bionic omits the Linux socket creation flags in sys/socket.h. */
#ifndef SOCK_CLOEXEC
#define SOCK_CLOEXEC O_CLOEXEC
#endif
#define WORKER "/system/bin/jason-camera-worker"
#define CONFIG "/vendor/etc/camera/camera_config.xml"

struct camera {
    camera_device_t device;
    pthread_mutex_t lock;
    pthread_t reader;
    int reader_joinable;
    int active;
    int socket;
    pid_t worker;
    int id;
    const gralloc_module_t *gralloc;
    preview_stream_ops_t *window;
    camera_notify_callback notify;
    camera_data_callback data;
    camera_request_memory memory;
    void *user;
    unsigned messages;
    unsigned frames;
    uint32_t picture, picture_sequence;
    int quality;
    int rotation;
    enum jason_focus_mode focus_mode;
    struct jason_focus_area focus_area;
    uint32_t focus_sequence;
    uint32_t pending_focus;
    int64_t focus_deadline;
    int focus_move_enabled;
    int focus_moving;
};

static pthread_mutex_t open_lock = PTHREAD_MUTEX_INITIALIZER;
static int in_use;

static struct camera *state(camera_device_t *device)
{
    return device->priv;
}

static int64_t monotonic_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* The caller holds camera->lock, so requests cannot interleave. */
static int send_worker_command(struct camera *camera, uint32_t action, uint32_t request)
{
    const struct jason_camera_command command = {
        .action = action,
        .request = request,
        .mode = camera->focus_mode,
        .area = camera->focus_area,
    };
    ssize_t count;
    do {
        count = send(camera->socket, &command, sizeof(command), MSG_NOSIGNAL | MSG_DONTWAIT);
    } while (count < 0 && errno == EINTR);
    if (count == sizeof(command))
        return 0;
    if (count < 0)
        return -errno;
    shutdown(camera->socket, SHUT_RDWR);
    return -EIO;
}

static int auto_focus(camera_device_t *device)
{
    struct camera *camera = state(device);
    int rc = 0;
    pthread_mutex_lock(&camera->lock);
    if (!camera->active) {
        rc = -ENODEV;
    } else {
        uint32_t request = ++camera->focus_sequence;
        if (!request)
            request = ++camera->focus_sequence;
        if (!camera->id)
            rc = send_worker_command(camera, JASON_AF_START, request);
        if (!rc) {
            camera->pending_focus = request;
            camera->focus_deadline = monotonic_ms() + JASON_FOCUS_TIMEOUT_MS;
        }
    }
    pthread_mutex_unlock(&camera->lock);
    return rc;
}

static int cancel_auto_focus(camera_device_t *device)
{
    struct camera *camera = state(device);
    int rc = 0;
    pthread_mutex_lock(&camera->lock);
    camera->pending_focus = 0;
    if (camera->active && !camera->id)
        rc = send_worker_command(camera, JASON_AF_CANCEL, 0);
    pthread_mutex_unlock(&camera->lock);
    return rc;
}

static int draw_frame(struct camera *camera, const uint8_t *frame)
{
    preview_stream_ops_t *window = camera->window;
    buffer_handle_t *buffer;
    int stride, rc;
    void *address = NULL;
    if (!window)
        return 0;
    rc = window->dequeue_buffer(window, &buffer, &stride);
    if (rc)
        return rc;
    rc = -EINVAL;
    if (stride >= WIDTH && window->lock_buffer(window, buffer) == 0 &&
        camera->gralloc->lock(camera->gralloc, *buffer, GRALLOC_USAGE_SW_WRITE_OFTEN,
                              0, 0, WIDTH, HEIGHT, &address) == 0) {
        if (address)
            jason_camera_rgba(frame, address, stride);
        rc = camera->gralloc->unlock(camera->gralloc, *buffer);
        if (rc == 0 && address)
            return window->enqueue_buffer(window, buffer);
    }
    window->cancel_buffer(window, buffer);
    return rc;
}

static void send_image(camera_data_callback callback, camera_request_memory memory, void *user,
                       int message, const uint8_t *payload, size_t size)
{
    camera_memory_t *buffer = memory(-1, size, 1, user);
    if (!buffer)
        return;
    if (buffer->data && buffer->size >= size) {
        memcpy(buffer->data, payload, size);
        callback(message, buffer, 0, NULL, user);
    }
    buffer->release(buffer);
}

static void deliver_frame(struct camera *camera, const uint8_t *frame,
                          const uint8_t *picture_frame, const struct jason_frame_status *status)
{
    camera_notify_callback notify;
    camera_data_callback callback;
    camera_request_memory memory;
    void *user;
    unsigned messages, frame_no;
    int picture, quality, rotation, display_error;
    int focus_done = 0, focused = 0, focus_move_changed = 0;
    int focus_moving = status->focus_moving != 0;

    pthread_mutex_lock(&camera->lock);
    if (!camera->active) {
        pthread_mutex_unlock(&camera->lock);
        return;
    }
    frame_no = ++camera->frames;
    display_error = draw_frame(camera, frame);
    picture = status->picture_request && camera->picture == status->picture_request;
    if (picture)
        camera->picture = 0;
    notify = camera->notify;
    callback = camera->data;
    memory = camera->memory;
    user = camera->user;
    messages = camera->messages;
    quality = camera->quality;
    rotation = camera->rotation;
    if (camera->focus_move_enabled && !camera->id && camera->focus_moving != focus_moving) {
        camera->focus_moving = focus_moving;
        focus_move_changed = 1;
    }
    if (camera->pending_focus) {
        if (camera->id) {
            /* HAL1 treats an explicit AF call on a fixed-focus sensor as a no-op. */
            focus_done = focused = 1;
        } else if (camera->pending_focus == status->focus_request) {
            focus_done = 1;
            focused = status->focused != 0;
        } else if (monotonic_ms() >= camera->focus_deadline) {
            focus_done = 1;
            send_worker_command(camera, JASON_AF_CANCEL, 0);
            __android_log_print(ANDROID_LOG_WARN, LOG_TAG, "AF result timed out: request=%u",
                                camera->pending_focus);
        }
        if (focus_done)
            camera->pending_focus = 0;
    }
    pthread_mutex_unlock(&camera->lock);
    if (frame_no == 1 || (display_error && frame_no <= 3))
        __android_log_print(ANDROID_LOG_INFO, LOG_TAG, "Camera %d frame %u display status %d", camera->id, frame_no, display_error);

    /* KitKat CameraClient takes its own lock during callbacks. */
    if (focus_move_changed && notify && (messages & CAMERA_MSG_FOCUS_MOVE))
        notify(CAMERA_MSG_FOCUS_MOVE, focus_moving, 0, user);
    if (focus_done && notify && (messages & CAMERA_MSG_FOCUS))
        notify(CAMERA_MSG_FOCUS, focused, 0, user);
    if (callback && memory && (messages & CAMERA_MSG_PREVIEW_FRAME))
        send_image(callback, memory, user, CAMERA_MSG_PREVIEW_FRAME, frame, JASON_CAMERA_FRAME_SIZE);
    if (picture) {
        uint8_t *jpeg;
        size_t size;
        int width = camera->id ? WIDTH : JASON_REAR_WIDTH;
        int height = camera->id ? HEIGHT : JASON_REAR_HEIGHT;
        if (notify && (messages & CAMERA_MSG_SHUTTER))
            notify(CAMERA_MSG_SHUTTER, 0, 0, user);
        if (jason_camera_jpeg(picture_frame, width, height, quality, rotation, &jpeg, &size) == 0) {
            if (callback && memory && (messages & CAMERA_MSG_COMPRESSED_IMAGE))
                send_image(callback, memory, user, CAMERA_MSG_COMPRESSED_IMAGE, jpeg, size);
            free(jpeg);
            __android_log_print(ANDROID_LOG_INFO, LOG_TAG, "Camera %d encoded %dx%d JPEG (%zu bytes)",
                                camera->id, width, height, size);
        } else if (notify && (messages & CAMERA_MSG_ERROR)) {
            notify(CAMERA_MSG_ERROR, CAMERA_ERROR_UNKNOWN, 0, user);
        }
    }
}

static int read_payload(int fd, void *data, size_t length)
{
    uint8_t *bytes = data;
    size_t done = 0;
    while (done < length) {
        struct pollfd input = { .fd = fd, .events = POLLIN };
        int rc = poll(&input, 1, 4500);
        ssize_t count;
        if (rc < 0 && errno == EINTR)
            continue;
        if (rc <= 0)
            return rc < 0 ? -errno : -ETIMEDOUT;
        count = read(fd, bytes + done, length - done);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return count < 0 ? -errno : -EPIPE;
        done += count;
    }
    return 0;
}

static void *preview_reader(void *opaque)
{
    struct camera *camera = opaque;
    uint8_t *frame = malloc(JASON_CAMERA_FRAME_SIZE);
    uint8_t *rear_picture = NULL;
    int rc = -ENOMEM;
    if (frame) {
        struct jason_frame_status status;
        while ((rc = read_payload(camera->socket, &status, sizeof(status))) == 0 &&
               (rc = read_payload(camera->socket, frame, JASON_CAMERA_FRAME_SIZE)) == 0) {
            const uint8_t *picture = frame;
            if (status.picture_request && !camera->id) {
                if (!rear_picture)
                    rear_picture = malloc(JASON_REAR_FRAME_SIZE);
                if (!rear_picture) {
                    rc = -ENOMEM;
                    break;
                }
                rc = read_payload(camera->socket, rear_picture, JASON_REAR_FRAME_SIZE);
                if (rc)
                    break;
                picture = rear_picture;
            }
            deliver_frame(camera, frame, picture, &status);
        }
    }
    free(rear_picture);
    free(frame);
    pthread_mutex_lock(&camera->lock);
    if (camera->active) {
        camera_notify_callback notify = camera->notify;
        void *user = camera->user;
        int report_focus = camera->pending_focus && (camera->messages & CAMERA_MSG_FOCUS);
        int report_picture = camera->picture && (camera->messages & CAMERA_MSG_ERROR);
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "Camera %d worker stream ended: %d", camera->id, rc);
        camera->active = 0;
        camera->picture = 0;
        camera->pending_focus = 0;
        shutdown(camera->socket, SHUT_RDWR);
        pthread_mutex_unlock(&camera->lock);
        if (report_focus && notify)
            notify(CAMERA_MSG_FOCUS, 0, 0, user);
        if (report_picture && notify)
            notify(CAMERA_MSG_ERROR, CAMERA_ERROR_UNKNOWN, 0, user);
        return NULL;
    }
    pthread_mutex_unlock(&camera->lock);
    return NULL;
}

static void reap_worker(pid_t pid)
{
    int attempts;
    for (attempts = 0; attempts < 100; attempts++) {
        pid_t result = waitpid(pid, NULL, WNOHANG);
        if (result == pid || (result < 0 && errno != EINTR))
            return;
        usleep(10000);
    }
    kill(pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
        ;
}

static void stop_preview(camera_device_t *device)
{
    struct camera *camera = state(device);
    if (!camera->reader_joinable)
        return;
    pthread_mutex_lock(&camera->lock);
    camera->active = 0;
    camera->picture = 0;
    camera->pending_focus = 0;
    camera->focus_moving = 0;
    shutdown(camera->socket, SHUT_RDWR);
    pthread_mutex_unlock(&camera->lock);
    pthread_join(camera->reader, NULL);
    reap_worker(camera->worker);
    close(camera->socket);
    camera->reader_joinable = 0;
}

static int preview_enabled(camera_device_t *device)
{
    struct camera *camera = state(device);
    int active;
    pthread_mutex_lock(&camera->lock);
    active = camera->active;
    pthread_mutex_unlock(&camera->lock);
    return active;
}

static int start_preview(camera_device_t *device)
{
    struct camera *camera = state(device);
    char id[] = { '0' + camera->id, 0 };
    char *const argv[] = { WORKER, id, JASON_CAMERA_PROTOCOL, NULL };
    char *const env[] = { "PATH=/system/bin", NULL };
    int sockets[2], rc;
    pid_t pid;

    if (preview_enabled(device))
        return 0;
    stop_preview(device);
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) < 0)
        return -errno;
    pid = fork();
    if (pid == 0) {
        if (dup2(sockets[1], STDIN_FILENO) < 0 || fcntl(STDIN_FILENO, F_SETFD, 0) < 0)
            _exit(126);
        close(sockets[0]);
        if (sockets[1] != STDIN_FILENO)
            close(sockets[1]);
        execve(WORKER, argv, env);
        _exit(127);
    }
    rc = -errno;
    close(sockets[1]);
    if (pid < 0) {
        close(sockets[0]);
        return rc;
    }

    pthread_mutex_lock(&camera->lock);
    camera->frames = 0;
    camera->worker = pid;
    camera->socket = sockets[0];
    camera->active = 1;
    rc = 0;
    if (!camera->id && (camera->focus_mode == JASON_FOCUS_AUTO || camera->focus_area.weight))
        rc = -send_worker_command(camera, JASON_AF_CONFIGURE, 0);
    if (!rc)
        rc = pthread_create(&camera->reader, NULL, preview_reader, camera);
    if (rc)
        camera->active = 0;
    pthread_mutex_unlock(&camera->lock);
    if (rc) {
        close(sockets[0]);
        reap_worker(pid);
        return -rc;
    }
    camera->reader_joinable = 1;
    return 0;
}

static int set_preview_window(camera_device_t *device, preview_stream_ops_t *window)
{
    struct camera *camera = state(device);
    int rc = 0, minimum;
    pthread_mutex_lock(&camera->lock);
    if (window && window != camera->window) {
        rc = window->get_min_undequeued_buffer_count(window, &minimum);
        if (!rc)
            rc = window->set_usage(window, PREVIEW_USAGE);
        if (!rc)
            rc = window->set_buffers_geometry(window, WIDTH, HEIGHT, HAL_PIXEL_FORMAT_RGBA_8888);
        if (!rc)
            rc = window->set_buffer_count(window, minimum + 2);
    }
    camera->window = rc ? NULL : window;
    pthread_mutex_unlock(&camera->lock);
    return rc;
}

static void set_callbacks(camera_device_t *device, camera_notify_callback notify,
                          camera_data_callback data, camera_data_timestamp_callback timestamp,
                          camera_request_memory memory, void *user)
{
    struct camera *camera = state(device);
    (void)timestamp;
    pthread_mutex_lock(&camera->lock);
    camera->notify = notify;
    camera->data = data;
    camera->memory = memory;
    camera->user = user;
    pthread_mutex_unlock(&camera->lock);
}

static void enable_messages(camera_device_t *device, int32_t messages)
{
    struct camera *camera = state(device);
    pthread_mutex_lock(&camera->lock);
    camera->messages |= messages;
    pthread_mutex_unlock(&camera->lock);
}

static void disable_messages(camera_device_t *device, int32_t messages)
{
    struct camera *camera = state(device);
    pthread_mutex_lock(&camera->lock);
    camera->messages &= ~messages;
    pthread_mutex_unlock(&camera->lock);
}

static int message_enabled(camera_device_t *device, int32_t message)
{
    struct camera *camera = state(device);
    int enabled;
    pthread_mutex_lock(&camera->lock);
    enabled = (camera->messages & message) != 0;
    pthread_mutex_unlock(&camera->lock);
    return enabled;
}

static int take_picture(camera_device_t *device)
{
    struct camera *camera = state(device);
    int rc = 0;
    pthread_mutex_lock(&camera->lock);
    if (!camera->active || camera->picture) {
        rc = -EBUSY;
    } else {
        uint32_t request = ++camera->picture_sequence;
        if (!request)
            request = ++camera->picture_sequence;
        rc = send_worker_command(camera, JASON_TAKE_PICTURE, request);
        if (!rc)
            camera->picture = request;
    }
    pthread_mutex_unlock(&camera->lock);
    return rc;
}

static int cancel_picture(camera_device_t *device)
{
    struct camera *camera = state(device);
    pthread_mutex_lock(&camera->lock);
    camera->picture = 0;
    pthread_mutex_unlock(&camera->lock);
    return 0;
}

static int parameter(const char *parameters, const char *key, char *out, size_t size)
{
    size_t key_size = strlen(key);
    while (*parameters) {
        size_t length = strcspn(parameters, ";");
        if (length > key_size && parameters[key_size] == '=' &&
            !strncmp(parameters, key, key_size)) {
            size_t value = length - key_size - 1;
            if (value >= size)
                return -EINVAL;
            memcpy(out, parameters + key_size + 1, value);
            out[value] = '\0';
            return 1;
        }
        parameters += length;
        if (*parameters)
            parameters++;
    }
    return 0;
}

static int expect_parameter(const char *parameters, const char *key, const char *expected)
{
    char value[40];
    int found = parameter(parameters, key, value, sizeof(value));
    return found < 0 || (found && strcmp(value, expected)) ? -EINVAL : 0;
}

static int integer_parameter(const char *parameters, const char *key, int low, int high, int *value)
{
    char text[20], *end;
    int found = parameter(parameters, key, text, sizeof(text));
    long number;
    if (found <= 0)
        return found;
    number = strtol(text, &end, 10);
    if (end == text || *end || number < low || number > high)
        return -EINVAL;
    *value = number;
    return 0;
}

static int focus_parameters(const char *parameters, int front,
                            enum jason_focus_mode *mode, struct jason_focus_area *area)
{
    char text[64];
    int length, end = 0;
    length = parameter(parameters, "focus-mode", text, sizeof(text));
    if (length < 0)
        return -EINVAL;
    if (length) {
        if (front && !strcmp(text, "fixed"))
            *mode = JASON_FOCUS_FIXED;
        else if (!front && !strcmp(text, "auto"))
            *mode = JASON_FOCUS_AUTO;
        else if (!front && !strcmp(text, "continuous-picture"))
            *mode = JASON_FOCUS_CONTINUOUS;
        else
            return -EINVAL;
    }
    length = parameter(parameters, "focus-areas", text, sizeof(text));
    if (length <= 0)
        return length;
    if (!strcmp(text, "(0,0,0,0,0)")) {
        memset(area, 0, sizeof(*area));
        return 0;
    }
    if (front || sscanf(text, "(%d,%d,%d,%d,%d)%n", &area->left, &area->top,
                       &area->right, &area->bottom, &area->weight, &end) != 5 ||
        text[end] || area->left < -1000 || area->top < -1000 || area->right > 1000 ||
        area->bottom > 1000 || area->left >= area->right || area->top >= area->bottom ||
        area->weight < 1 || area->weight > 1000)
        return -EINVAL;
    return 0;
}

static const char *picture_size(const struct camera *camera)
{
    return camera->id ? "640x480" : "1280x960";
}

static int set_parameters(camera_device_t *device, const char *parameters)
{
    struct camera *camera = state(device);
    int quality, rotation;
    enum jason_focus_mode mode;
    struct jason_focus_area area;
    if (!parameters || expect_parameter(parameters, "preview-size", "640x480") ||
        expect_parameter(parameters, "picture-size", picture_size(camera)) ||
        expect_parameter(parameters, "preview-format", "yuv420sp") ||
        expect_parameter(parameters, "picture-format", "jpeg"))
        return -EINVAL;
    pthread_mutex_lock(&camera->lock);
    quality = camera->quality;
    rotation = camera->rotation;
    mode = camera->focus_mode;
    area = camera->focus_area;
    if (focus_parameters(parameters, camera->id, &mode, &area) ||
        integer_parameter(parameters, "jpeg-quality", 1, 100, &quality) ||
        integer_parameter(parameters, "rotation", 0, 270, &rotation) || rotation % 90) {
        pthread_mutex_unlock(&camera->lock);
        return -EINVAL;
    }
    if (mode != camera->focus_mode || memcmp(&area, &camera->focus_area, sizeof(area))) {
        enum jason_focus_mode old_mode = camera->focus_mode;
        struct jason_focus_area old_area = camera->focus_area;
        int rc = 0;
        camera->focus_mode = mode;
        camera->focus_area = area;
        if (camera->active && !camera->id)
            rc = send_worker_command(camera, JASON_AF_CONFIGURE, 0);
        if (rc) {
            camera->focus_mode = old_mode;
            camera->focus_area = old_area;
            pthread_mutex_unlock(&camera->lock);
            return rc;
        }
    }
    camera->quality = quality;
    camera->rotation = rotation;
    pthread_mutex_unlock(&camera->lock);
    return 0;
}

static char *get_parameters(camera_device_t *device)
{
    struct camera *camera = state(device);
    char *parameters = NULL;
    const char *focus;
    const struct jason_focus_area *area = &camera->focus_area;
    pthread_mutex_lock(&camera->lock);
    focus = camera->id ? "fixed" : camera->focus_mode == JASON_FOCUS_AUTO ? "auto" : "continuous-picture";
    if (asprintf(&parameters,
        "preview-size=640x480;preview-size-values=640x480;preview-format=yuv420sp;"
        "preview-format-values=yuv420sp;preview-frame-rate=30;preview-frame-rate-values=30;"
        "preview-fps-range=15000,30000;preview-fps-range-values=(15000,30000);"
        "picture-size=%s;picture-size-values=%s;picture-format=jpeg;picture-format-values=jpeg;"
        "jpeg-quality=%d;jpeg-thumbnail-quality=90;jpeg-thumbnail-width=0;jpeg-thumbnail-height=0;"
        "jpeg-thumbnail-size-values=0x0;rotation=%d;focus-mode=%s;focus-mode-values=%s;"
        "max-num-focus-areas=%d;focus-areas=(%d,%d,%d,%d,%d);"
        "focus-distances=0.4,1.0,Infinity;focal-length=%.3f;horizontal-view-angle=65;vertical-view-angle=51;"
        "flash-mode=off;flash-mode-values=off;whitebalance=auto;whitebalance-values=auto;"
        "effect=none;effect-values=none;scene-mode=auto;scene-mode-values=auto;"
        "antibanding=auto;antibanding-values=auto;zoom-supported=false;max-zoom=0;"
        "min-exposure-compensation=0;max-exposure-compensation=0;exposure-compensation=0;"
        "exposure-compensation-step=0;video-size=640x480;video-size-values=640x480;"
        "preferred-preview-size-for-video=640x480;video-frame-format=yuv420sp;"
        "video-stabilization-supported=false;recording-hint=false;max-num-detected-faces-hw=0",
        picture_size(camera), picture_size(camera), camera->quality, camera->rotation,
        focus, camera->id ? "fixed" : "auto,continuous-picture",
        camera->id ? 0 : 1, area->left, area->top, area->right, area->bottom, area->weight,
        camera->id ? 3.519 : 3.820) < 0)
        parameters = NULL;
    pthread_mutex_unlock(&camera->lock);
    return parameters;
}

static void put_parameters(camera_device_t *device, char *parameters)
{
    (void)device;
    free(parameters);
}

static int unsupported(camera_device_t *device)
{
    (void)device;
    return -ENOSYS;
}

static int recording_enabled(camera_device_t *device)
{
    (void)device;
    return 0;
}

static int metadata_buffers(camera_device_t *device, int enable)
{
    return enable ? unsupported(device) : 0;
}

static void stop_recording(camera_device_t *device)
{
    (void)device;
}

static void release_recording_frame(camera_device_t *device, const void *frame)
{
    (void)device;
    (void)frame;
}

static int send_command(camera_device_t *device, int32_t command, int32_t a, int32_t b)
{
    struct camera *camera = state(device);
    (void)b;
    if (command == CAMERA_CMD_ENABLE_SHUTTER_SOUND)
        return 0;
    if (command != CAMERA_CMD_ENABLE_FOCUS_MOVE_MSG)
        return -ENOSYS;
    pthread_mutex_lock(&camera->lock);
    camera->focus_move_enabled = a != 0;
    if (!camera->focus_move_enabled)
        camera->focus_moving = 0;
    pthread_mutex_unlock(&camera->lock);
    return 0;
}

static int dump(camera_device_t *device, int fd)
{
    struct camera *camera = state(device);
    char summary[120];
    int length;
    pthread_mutex_lock(&camera->lock);
    length = snprintf(summary, sizeof(summary), "Jason camera %d: active=%d frames=%u worker=%d\n",
                      camera->id, camera->active, camera->frames,
                      camera->active ? camera->worker : 0);
    pthread_mutex_unlock(&camera->lock);
    return write(fd, summary, length) < 0 ? -errno : 0;
}

static camera_device_ops_t camera_ops = {
    .set_preview_window = set_preview_window,
    .set_callbacks = set_callbacks,
    .enable_msg_type = enable_messages,
    .disable_msg_type = disable_messages,
    .msg_type_enabled = message_enabled,
    .start_preview = start_preview,
    .stop_preview = stop_preview,
    .preview_enabled = preview_enabled,
    .store_meta_data_in_buffers = metadata_buffers,
    .start_recording = unsupported,
    .stop_recording = stop_recording,
    .recording_enabled = recording_enabled,
    .release_recording_frame = release_recording_frame,
    .auto_focus = auto_focus,
    .cancel_auto_focus = cancel_auto_focus,
    .take_picture = take_picture,
    .cancel_picture = cancel_picture,
    .set_parameters = set_parameters,
    .get_parameters = get_parameters,
    .put_parameters = put_parameters,
    .send_command = send_command,
    .release = stop_preview,
    .dump = dump,
};

static int close_camera(hw_device_t *device)
{
    struct camera *camera = state((camera_device_t *)device);
    stop_preview(&camera->device);
    pthread_mutex_destroy(&camera->lock);
    free(camera);
    pthread_mutex_lock(&open_lock);
    in_use = 0;
    pthread_mutex_unlock(&open_lock);
    return 0;
}

static int camera_count(void)
{
    /* CameraService calls this during mediaserver startup. Only check local
     * files. The Qualcomm loader and sensor ioctls run after start_preview. */
    return access(WORKER, X_OK) == 0 && access(CONFIG, R_OK) == 0 ? 2 : 0;
}

static int camera_info(int id, struct camera_info *info)
{
    if (id < 0 || id >= camera_count() || !info)
        return -EINVAL;
    memset(info, 0, sizeof(*info));
    info->facing = id ? CAMERA_FACING_FRONT : CAMERA_FACING_BACK;
    info->orientation = id ? 270 : 90;
    info->device_version = CAMERA_DEVICE_API_VERSION_1_0;
    return 0;
}

static int open_camera(const hw_module_t *module, const char *id, hw_device_t **out)
{
    struct camera *camera;
    const hw_module_t *gralloc;
    int rc;
    if (!id || !out || (strcmp(id, "0") && strcmp(id, "1")) || !camera_count())
        return -EINVAL;
    rc = hw_get_module(GRALLOC_HARDWARE_MODULE_ID, &gralloc);
    if (rc)
        return rc;
    pthread_mutex_lock(&open_lock);
    if (in_use) {
        pthread_mutex_unlock(&open_lock);
        return -EBUSY;
    }
    camera = calloc(1, sizeof(*camera));
    if (!camera) {
        pthread_mutex_unlock(&open_lock);
        return -ENOMEM;
    }
    rc = pthread_mutex_init(&camera->lock, NULL);
    if (rc) {
        free(camera);
        pthread_mutex_unlock(&open_lock);
        return -rc;
    }
    camera->id = id[0] - '0';
    camera->focus_mode = camera->id ? JASON_FOCUS_FIXED : JASON_FOCUS_CONTINUOUS;
    camera->quality = 90;
    camera->gralloc = (const gralloc_module_t *)gralloc;
    camera->device.common.tag = HARDWARE_DEVICE_TAG;
    camera->device.common.version = CAMERA_DEVICE_API_VERSION_1_0;
    camera->device.common.module = (hw_module_t *)module;
    camera->device.common.close = close_camera;
    camera->device.ops = &camera_ops;
    camera->device.priv = camera;
    *out = &camera->device.common;
    in_use = 1;
    pthread_mutex_unlock(&open_lock);
    return 0;
}

static hw_module_methods_t camera_methods = { .open = open_camera };
camera_module_t HAL_MODULE_INFO_SYM = {
    .common = {
        .tag = HARDWARE_MODULE_TAG,
        .module_api_version = CAMERA_MODULE_API_VERSION_2_0,
        .hal_api_version = HARDWARE_HAL_API_VERSION,
        .id = CAMERA_HARDWARE_MODULE_ID,
        .name = "Jason KitKat Camera",
        .author = "Retro Android Ports",
        .methods = &camera_methods,
    },
    .get_number_of_cameras = camera_count,
    .get_camera_info = camera_info,
};
