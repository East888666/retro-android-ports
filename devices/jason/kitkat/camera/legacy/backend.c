/* ARM32 preview producer used by the isolated worker and diagnostic. */
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <android/log.h>
#include <linux/ion.h>
#include <linux/videodev2.h>
#include "mm_camera_interface.h"
#include "hyb.h"
#include "backend.h"

#define WIDTH JASON_CAMERA_WIDTH
#define HEIGHT JASON_CAMERA_HEIGHT
#define NUM_BUFFERS 8
#define LOG_TAG "JasonCameraWorker"
#define FRAME_TARGET 45
#define PREVIEW_FEATURES (CAM_QCOM_FEATURE_CROP | CAM_QCOM_FEATURE_SCALE)
/* Jason kernel ION_SYSTEM_HEAP_ID. */
#define ION_SYSTEM_HEAP_MASK (1U << 25)

struct allocation {
    void *data;
    size_t length;
    int fd;
};

struct stream {
    uint32_t id;
    struct allocation info;
    int info_mapped;
    int ion;
    unsigned int num_planes;
    struct allocation buffers[NUM_BUFFERS];
    cam_frame_len_offset_t planes;
};

struct preview {
    mm_camera_vtbl_t *camera;
    uint32_t channel;
    int ion;
    sem_t ready;
    unsigned int frames;
    const char *output;
    int saved;
    int socket_fd;
    uint8_t id;
    unsigned int width, height;
    unsigned char *packed;
    unsigned char *picture;
    uint32_t pending_picture;
    struct stream image;
    struct stream metadata;
    pthread_mutex_t state_lock;
    uint32_t pending_focus;
    int focus_config_error;
    uint32_t af_state;
    struct jason_frame_status focus_result;
};

static int allocate(int ion, size_t length, struct allocation *out)
{
    struct ion_allocation_data alloc = {0};
    struct ion_fd_data fd = {0};
    struct ion_handle_data handle;
    int rc;

    alloc.len = length;
    alloc.align = 4096;
    alloc.heap_mask = ION_SYSTEM_HEAP_MASK;
    if (ioctl(ion, ION_IOC_ALLOC, &alloc) < 0) {
        perror("ION_IOC_ALLOC");
        return -1;
    }
    fd.handle = alloc.handle;
    rc = ioctl(ion, ION_IOC_SHARE, &fd);
    if (rc < 0)
        perror("ION_IOC_SHARE");
    handle.handle = alloc.handle;
    ioctl(ion, ION_IOC_FREE, &handle);
    if (rc < 0)
        return -1;
    out->data = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd.fd, 0);
    if (out->data == MAP_FAILED) {
        perror("mmap ION");
        close(fd.fd);
        out->data = NULL;
        return -1;
    }
    out->length = length;
    out->fd = fd.fd;
    memset(out->data, 0, length);
    return 0;
}

static void release(struct allocation *mem)
{
    if (mem->data != NULL) {
        munmap(mem->data, mem->length);
        close(mem->fd);
        mem->data = NULL;
    }
}

static int put_buffers(mm_camera_map_unmap_ops_tbl_t *ops, void *opaque)
{
    struct stream *stream = opaque;
    unsigned int i;
    for (i = 0; i < NUM_BUFFERS; i++) {
        if (stream->buffers[i].data != NULL) {
            ops->unmap_ops(i, -1, CAM_MAPPING_BUF_TYPE_STREAM_BUF, ops->userdata);
            release(&stream->buffers[i]);
        }
    }
    return 0;
}

static int get_buffers(cam_frame_len_offset_t *planes, uint8_t *count,
                       uint8_t **reg_flags, mm_camera_buf_def_t **buffers,
                       mm_camera_map_unmap_ops_tbl_t *ops, void *opaque)
{
    struct stream *stream = opaque;
    mm_camera_buf_def_t *descriptors;
    uint8_t *flags;
    unsigned int i, plane;

    printf("Buffer request: %u planes, %u bytes\n", planes->num_planes, planes->frame_len);
    if (planes->num_planes != stream->num_planes || planes->frame_len == 0 || planes->frame_len > 4194304)
        return -1;
    descriptors = calloc(NUM_BUFFERS, sizeof(*descriptors));
    flags = calloc(NUM_BUFFERS, sizeof(*flags));
    if (descriptors == NULL || flags == NULL)
        goto fail;
    stream->planes = *planes;
    for (i = 0; i < NUM_BUFFERS; i++) {
        struct allocation *mem = &stream->buffers[i];
        mm_camera_buf_def_t *buf = &descriptors[i];
        uint32_t offset = 0;
        if (allocate(stream->ion, planes->frame_len, mem) != 0)
            goto fail;
        buf->buf_idx = i;
        buf->fd = mem->fd;
        buf->buffer = mem->data;
        buf->frame_len = mem->length;
        buf->mem_info = mem;
        buf->planes_buf.num_planes = planes->num_planes;
        for (plane = 0; plane < planes->num_planes; plane++) {
            struct v4l2_plane *desc = &buf->planes_buf.planes[plane];
            desc->length = planes->mp[plane].len;
            desc->m.userptr = mem->fd;
            desc->data_offset = planes->mp[plane].offset;
            desc->reserved[0] = offset;
            offset += desc->length;
        }
        if (ops->map_ops(i, -1, mem->fd, mem->length, mem->data,
                         CAM_MAPPING_BUF_TYPE_STREAM_BUF, ops->userdata) != 0) {
            printf("Mapping stream buffer %u failed\n", i);
            release(mem);
            goto fail;
        }
        flags[i] = 1;
    }
    *count = NUM_BUFFERS;
    *reg_flags = flags;
    *buffers = descriptors;
    return 0;
fail:
    put_buffers(ops, opaque);
    free(flags);
    free(descriptors);
    return -1;
}

static int cache_sync(uint32_t index, void *opaque)
{
    (void)index;
    (void)opaque;
    /* The probe allocates uncached ION buffers. */
    return 0;
}

static void half_row(unsigned char *dest, const unsigned char *source, int stride,
                     unsigned int plane)
{
    unsigned int x;
    if (plane == 0) {
        for (x = 0; x < WIDTH; x++) {
            unsigned int col = 2 * x;
            dest[x] = (source[col] + source[col + 1] +
                       source[col + stride] + source[col + stride + 1] + 2) / 4;
        }
    } else {
        /* NV21 chroma is VU pairs. Keep both samples from the same pair. */
        for (x = 0; x < WIDTH; x += 2) {
            dest[x] = source[2 * x];
            dest[x + 1] = source[2 * x + 1];
        }
    }
}

static int pack_frame(const struct preview *preview, const mm_camera_buf_def_t *frame,
                      int take_picture)
{
    unsigned int plane;
    size_t base = 0;
    unsigned char *dest = preview->packed;
    unsigned char *picture = take_picture ? preview->picture : NULL;
    int downsample = preview->width != WIDTH;
    for (plane = 0; plane < 2; plane++) {
        const cam_mp_len_offset_t *layout = &preview->image.planes.mp[plane];
        unsigned int rows = plane == 0 ? preview->height : preview->height / 2;
        int stride = layout->stride_in_bytes > 0 ? layout->stride_in_bytes : layout->stride;
        unsigned int row;
        if (stride < (int)preview->width || base > frame->frame_len ||
            (uint64_t)layout->offset + (uint64_t)(rows - 1) * stride + preview->width > layout->len ||
            layout->len > frame->frame_len - base) {
            fprintf(stderr, "Unexpected preview plane %u layout\n", plane);
            return -1;
        }
        for (row = 0; row < rows; row++) {
            const unsigned char *source = (const unsigned char *)frame->buffer +
                base + layout->offset + row * stride;
            if (picture) {
                memcpy(picture, source, preview->width);
                picture += preview->width;
            }
            if (!downsample) {
                memcpy(dest, source, WIDTH);
                dest += WIDTH;
            } else if (!(row & 1)) {
                half_row(dest, source, stride, plane);
                dest += WIDTH;
            }
        }
        base += layout->len;
    }
    return 0;
}

static int save_frame(const struct preview *preview)
{
    FILE *file = fopen(preview->output, "wb");
    int result;
    if (file == NULL) {
        perror("Open preview output");
        return -1;
    }
    result = fwrite(preview->packed, 1, JASON_CAMERA_FRAME_SIZE, file) == JASON_CAMERA_FRAME_SIZE ? 0 : -1;
    if (fclose(file) != 0)
        result = -1;
    return result;
}

static int send_payload(int fd, const void *data, size_t size)
{
    const unsigned char *payload = data;
    while (size) {
        ssize_t len = send(fd, payload, size, MSG_NOSIGNAL);
        if (len < 0 && errno == EINTR)
            continue;
        if (len <= 0)
            return -1;
        payload += len;
        size -= len;
    }
    return 0;
}

static int send_frame(struct preview *preview, const mm_camera_buf_def_t *frame)
{
    struct jason_frame_status status;
    pthread_mutex_lock(&preview->state_lock);
    status = preview->focus_result;
    status.focus_moving = preview->af_state == CAM_AF_STATE_PASSIVE_SCAN;
    status.picture_request = preview->pending_picture;
    preview->focus_result.focus_request = 0;
    preview->pending_picture = 0;
    pthread_mutex_unlock(&preview->state_lock);
    if (pack_frame(preview, frame, status.picture_request != 0) ||
        send_payload(preview->socket_fd, &status, sizeof(status)) ||
        send_payload(preview->socket_fd, preview->packed, JASON_CAMERA_FRAME_SIZE))
        return -1;
    if (status.picture_request && preview->picture)
        return send_payload(preview->socket_fd, preview->picture, JASON_REAR_FRAME_SIZE);
    return 0;
}

static void metadata_frame(mm_camera_super_buf_t *bundle, void *opaque)
{
    struct preview *preview = opaque;
    mm_camera_buf_def_t *frame = bundle->bufs[0];
    if (!frame)
        return;
    if (frame->buffer && frame->frame_len >= sizeof(metadata_buffer_t)) {
        const metadata_buffer_t *meta = frame->buffer;
        if (meta->is_valid[CAM_INTF_META_AF_STATE]) {
            uint32_t state = meta->data.member_variable_CAM_INTF_META_AF_STATE[0];
            int changed = meta->is_valid[CAM_INTF_AF_STATE_TRANSITION] &&
                meta->data.member_variable_CAM_INTF_AF_STATE_TRANSITION[0];
            pthread_mutex_lock(&preview->state_lock);
            if (preview->pending_focus && (changed || state != preview->af_state) &&
                (state == CAM_AF_STATE_FOCUSED_LOCKED || state == CAM_AF_STATE_NOT_FOCUSED_LOCKED)) {
                preview->focus_result.focus_request = preview->pending_focus;
                preview->focus_result.focused = state == CAM_AF_STATE_FOCUSED_LOCKED;
                preview->pending_focus = 0;
                __android_log_print(ANDROID_LOG_INFO, LOG_TAG, "AF result: request=%u state=%u",
                                    preview->focus_result.focus_request, state);
            }
            preview->af_state = state;
            pthread_mutex_unlock(&preview->state_lock);
        }
    }
    preview->camera->ops->qbuf(bundle->camera_handle, bundle->ch_id, frame);
}

static void preview_frame(mm_camera_super_buf_t *bundle, void *opaque)
{
    struct preview *preview = opaque;
    mm_camera_buf_def_t *frame = bundle->bufs[0];
    int failed = 0;
    if (frame == NULL)
        return;
    preview->frames++;
    if (preview->socket_fd >= 0) {
        if (frame->buffer == NULL || send_frame(preview, frame))
            failed = 1;
    } else if (preview->frames == FRAME_TARGET && frame->buffer != NULL) {
        preview->saved = pack_frame(preview, frame, 0) == 0 && save_frame(preview) == 0;
    }
    preview->camera->ops->qbuf(bundle->camera_handle, bundle->ch_id, frame);
    if (failed)
        shutdown(preview->socket_fd, SHUT_RDWR);
    if (preview->socket_fd < 0 && preview->frames == FRAME_TARGET)
        sem_post(&preview->ready);
}

static int configure_stream(struct preview *preview, struct stream *stream,
                            const cam_padding_info_t *padding, int metadata)
{
    const mm_camera_ops_t *ops = preview->camera->ops;
    uint32_t handle = preview->camera->camera_handle;
    mm_camera_stream_config_t config = {0};

    stream->ion = preview->ion;
    stream->num_planes = metadata ? 1 : 2;
    stream->id = ops->add_stream(handle, preview->channel);
    if (!stream->id || allocate(preview->ion, sizeof(cam_stream_info_t), &stream->info))
        return -1;
    if (ops->map_stream_buf(handle, preview->channel, stream->id, CAM_MAPPING_BUF_TYPE_STREAM_INFO,
                            0, -1, stream->info.fd, stream->info.length, stream->info.data))
        return -1;
    stream->info_mapped = 1;
    config.stream_info = stream->info.data;
    config.stream_info->stream_type = metadata ? CAM_STREAM_TYPE_METADATA : CAM_STREAM_TYPE_PREVIEW;
    config.stream_info->streaming_mode = CAM_STREAMING_MODE_CONTINUOUS;
    config.stream_info->fmt = CAM_FORMAT_YUV_420_NV21;
    config.stream_info->pp_config.feature_mask = metadata ? 0 : PREVIEW_FEATURES;
    config.stream_info->dim.width = metadata ? (int)sizeof(metadata_buffer_t) : (int)preview->width;
    config.stream_info->dim.height = metadata ? 1 : (int)preview->height;
    config.stream_info->num_bufs = NUM_BUFFERS;
    config.padding_info = *padding;
    config.mem_vtbl.get_bufs = get_buffers;
    config.mem_vtbl.put_bufs = put_buffers;
    config.mem_vtbl.invalidate_buf = cache_sync;
    config.mem_vtbl.clean_invalidate_buf = cache_sync;
    config.mem_vtbl.clean_buf = cache_sync;
    config.mem_vtbl.user_data = stream;
    config.stream_cb = metadata ? metadata_frame : preview_frame;
    config.userdata = preview;
    return ops->config_stream(handle, preview->channel, stream->id, &config);
}

static void delete_stream(struct preview *preview, struct stream *stream)
{
    const mm_camera_ops_t *ops = preview->camera->ops;
    uint32_t handle = preview->camera->camera_handle;
    if (stream->info_mapped)
        ops->unmap_stream_buf(handle, preview->channel, stream->id,
                              CAM_MAPPING_BUF_TYPE_STREAM_INFO, 0, -1);
    if (stream->id)
        ops->delete_stream(handle, preview->channel, stream->id);
    release(&stream->info);
}

static void select_focus_mode(parm_buffer_t *params, uint32_t mode)
{
    params->data.member_variable_CAM_INTF_PARM_FOCUS_MODE[0] =
        mode == JASON_FOCUS_AUTO ? CAM_FOCUS_MODE_AUTO : CAM_FOCUS_MODE_CONTINOUS_PICTURE;
    params->is_valid[CAM_INTF_PARM_FOCUS_MODE] = 1;
}

static int apply_focus_parameters(struct preview *preview, parm_buffer_t *params,
                                  const struct jason_camera_command *command)
{
    const struct jason_focus_area *area = &command->area;
    cam_roi_info_t *roi = &params->data.member_variable_CAM_INTF_PARM_AF_ROI[0];
    memset(params->is_valid, 0, sizeof(params->is_valid));
    select_focus_mode(params, command->mode);
    memset(roi, 0, sizeof(*roi));
    if (area->weight) {
        roi->num_roi = 1;
        roi->weight[0] = area->weight;
        roi->roi[0].left = (area->left + 1000) * preview->width / 2000;
        roi->roi[0].top = (area->top + 1000) * preview->height / 2000;
        roi->roi[0].width = ((area->right - area->left) * preview->width + 1999) / 2000;
        roi->roi[0].height = ((area->bottom - area->top) * preview->height + 1999) / 2000;
    }
    params->is_valid[CAM_INTF_PARM_AF_ROI] = 1;
    return preview->camera->ops->set_parms(preview->camera->camera_handle, params);
}

static void handle_focus_command(struct preview *preview, parm_buffer_t *params,
                                 const struct jason_camera_command *command)
{
    const mm_camera_ops_t *ops = preview->camera->ops;
    uint32_t handle = preview->camera->camera_handle;
    int rc;

    if (command->action == JASON_AF_CONFIGURE) {
        rc = apply_focus_parameters(preview, params, command);
        preview->focus_config_error = rc;
        if (rc)
            __android_log_print(ANDROID_LOG_WARN, LOG_TAG, "AF parameters rejected: %d", rc);
        return;
    }
    pthread_mutex_lock(&preview->state_lock);
    preview->pending_focus = 0;
    preview->focus_result.focus_request = 0;
    pthread_mutex_unlock(&preview->state_lock);
    if (command->action == JASON_AF_CANCEL) {
        ops->cancel_auto_focus(handle);
        return;
    }
    rc = preview->focus_config_error;
    if (!rc) {
        pthread_mutex_lock(&preview->state_lock);
        preview->pending_focus = command->request;
        pthread_mutex_unlock(&preview->state_lock);
        rc = ops->do_auto_focus(handle);
    }
    __android_log_print(ANDROID_LOG_INFO, LOG_TAG, "AF start: request=%u mode=%u area=%d,%d,%d,%d rc=%d",
                        command->request, command->mode, command->area.left, command->area.top,
                        command->area.right, command->area.bottom, rc);
    if (rc) {
        pthread_mutex_lock(&preview->state_lock);
        preview->pending_focus = 0;
        preview->focus_result = (struct jason_frame_status){ .focus_request = command->request };
        pthread_mutex_unlock(&preview->state_lock);
    }
}

static void wait_for_peer(struct preview *preview, parm_buffer_t *params)
{
    struct jason_camera_command command;
    for (;;) {
        ssize_t length = recv(preview->socket_fd, &command, sizeof(command), MSG_WAITALL);
        if (length < 0 && errno == EINTR)
            continue;
        if (length != (ssize_t)sizeof(command))
            break;
        if (command.action == JASON_TAKE_PICTURE) {
            pthread_mutex_lock(&preview->state_lock);
            preview->pending_picture = command.request;
            pthread_mutex_unlock(&preview->state_lock);
        } else if (preview->metadata.id && command.action <= JASON_AF_CANCEL) {
            handle_focus_command(preview, params, &command);
        }
    }
    shutdown(preview->socket_fd, SHUT_RDWR);
}

static int capture_preview(struct preview *preview)
{
    const mm_camera_ops_t *ops = preview->camera->ops;
    uint32_t handle = preview->camera->camera_handle;
    struct allocation caps = {0}, params = {0};
    const cam_padding_info_t *padding;
    cam_stream_size_info_t sizes;
    parm_buffer_t *parameters;
    struct timespec deadline;
    int with_metadata = preview->id == 0 && preview->socket_fd >= 0;
    int caps_mapped = 0, params_mapped = 0, started = 0;
    int rc, result = 1;

    preview->ion = open("/dev/ion", O_RDONLY | O_CLOEXEC);
    if (preview->ion < 0) {
        perror("open /dev/ion");
        return 1;
    }
    if (allocate(preview->ion, sizeof(cam_capability_t), &caps) != 0)
        goto done;
    rc = ops->map_buf(handle, CAM_MAPPING_BUF_TYPE_CAPABILITY, caps.fd, caps.length, caps.data);
    printf("Map capability: %d\n", rc);
    if (rc != 0)
        goto done;
    caps_mapped = 1;
    rc = ops->query_capability(handle);
    printf("Query capability: %d\n", rc);
    if (rc != 0)
        goto done;
    if (allocate(preview->ion, sizeof(parm_buffer_t), &params) != 0)
        goto done;
    rc = ops->map_buf(handle, CAM_MAPPING_BUF_TYPE_PARM_BUF, params.fd, params.length, params.data);
    printf("Map parameters: %d\n", rc);
    if (rc != 0)
        goto done;
    params_mapped = 1;
    memset(&sizes, 0, sizeof(sizes));
    /* Metadata has its own stream but consumes no HAL1 ISP output path. */
    sizes.num_streams = 1;
    sizes.type[0] = CAM_STREAM_TYPE_PREVIEW;
    sizes.format[0] = CAM_FORMAT_YUV_420_NV21;
    sizes.postprocess_mask[0] = PREVIEW_FEATURES;
    sizes.stream_sizes[0].width = preview->width;
    sizes.stream_sizes[0].height = preview->height;
    sizes.buffer_info.min_buffers = NUM_BUFFERS;
    sizes.buffer_info.max_buffers = NUM_BUFFERS;
    parameters = params.data;
    parameters->data.member_variable_CAM_INTF_META_STREAM_INFO[0] = sizes;
    parameters->is_valid[CAM_INTF_META_STREAM_INFO] = 1;
    parameters->data.member_variable_CAM_INTF_PARM_HAL_VERSION[0] = CAM_HAL_V1;
    parameters->is_valid[CAM_INTF_PARM_HAL_VERSION] = 1;
    parameters->data.member_variable_CAM_INTF_PARM_FPS_RANGE[0] =
        (cam_fps_range_t){15.0f, 30.0f, 15.0f, 30.0f};
    parameters->is_valid[CAM_INTF_PARM_FPS_RANGE] = 1;
    if (preview->id == 0)
        select_focus_mode(parameters, JASON_FOCUS_CONTINUOUS);
    rc = ops->set_parms(handle, parameters);
    printf("Set preview parameters: %d\n", rc);
    if (rc != 0)
        goto done;
    preview->channel = ops->add_channel(handle, NULL, NULL, NULL);
    printf("Channel: %u\n", preview->channel);
    if (preview->channel == 0)
        goto done;
    padding = &((const cam_capability_t *)caps.data)->padding_info;
    if (with_metadata && configure_stream(preview, &preview->metadata, padding, 1)) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "Configure metadata stream failed");
        goto done;
    }
    if (configure_stream(preview, &preview->image, padding, 0)) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "Configure preview stream failed");
        goto done;
    }
    rc = ops->start_channel(handle, preview->channel);
    printf("Start preview: %d\n", rc);
    if (rc != 0)
        goto done;
    started = 1;
    if (preview->socket_fd >= 0) {
        wait_for_peer(preview, parameters);
        result = 0;
        goto done;
    }
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 8;
    do {
        rc = sem_timedwait(&preview->ready, &deadline);
    } while (rc != 0 && errno == EINTR);
    if (rc != 0)
        perror("Wait for preview frames");
    result = rc != 0 || !preview->saved;
done:
    if (started && ops->stop_channel(handle, preview->channel) != 0)
        result = 1;
    delete_stream(preview, &preview->image);
    delete_stream(preview, &preview->metadata);
    if (preview->channel)
        ops->delete_channel(handle, preview->channel);
    if (params_mapped)
        ops->unmap_buf(handle, CAM_MAPPING_BUF_TYPE_PARM_BUF);
    if (caps_mapped)
        ops->unmap_buf(handle, CAM_MAPPING_BUF_TYPE_CAPABILITY);
    release(&params);
    release(&caps);
    close(preview->ion);
    printf("Preview frames: %u, saved: %d\n", preview->frames, preview->saved);
    return result;
}

static int run_camera(const char *root, uint8_t id, const char *output, int socket_fd)
{
    typedef uint8_t (*count_fn)(void);
    typedef int32_t (*open_fn)(uint8_t, mm_camera_vtbl_t **);
    struct preview preview = {0};
    void *interface;
    count_fn get_count;
    open_fn camera_open;
    int rc, result;
    int rear_stream = id == 0 && socket_fd >= 0;

    preview.id = id;
    preview.output = output;
    preview.socket_fd = socket_fd;
    preview.width = rear_stream ? JASON_REAR_WIDTH : WIDTH;
    preview.height = rear_stream ? JASON_REAR_HEIGHT : HEIGHT;
    setvbuf(stdout, NULL, _IONBF, 0);
    hyb_set_root(root);
    interface = hyb_dlopen("/vendor/lib/libmmcamera_interface.so", RTLD_NOW);
    if (interface == NULL) {
        fprintf(stderr, "%s\n", hyb_dlerror());
        return 1;
    }
    get_count = (count_fn)hyb_dlsym(interface, "get_num_of_cameras");
    camera_open = (open_fn)hyb_dlsym(interface, "camera_open");
    if (get_count == NULL || camera_open == NULL || id >= get_count())
        return 1;
    if (sem_init(&preview.ready, 0, 0) != 0) {
        perror("sem_init");
        return 1;
    }
    if (pthread_mutex_init(&preview.state_lock, NULL)) {
        sem_destroy(&preview.ready);
        return 1;
    }
    rc = camera_open(id, &preview.camera);
    printf("Camera %u open: %d\n", (unsigned int)id, rc);
    if (rc != 0 || preview.camera == NULL) {
        pthread_mutex_destroy(&preview.state_lock);
        sem_destroy(&preview.ready);
        return 1;
    }
    preview.packed = malloc(JASON_CAMERA_FRAME_SIZE);
    if (rear_stream)
        preview.picture = malloc(JASON_REAR_FRAME_SIZE);
    result = !preview.packed || (rear_stream && !preview.picture) || capture_preview(&preview);
    free(preview.picture);
    free(preview.packed);
    rc = preview.camera->ops->close_camera(preview.camera->camera_handle);
    printf("Camera %u close: %d\n", (unsigned int)id, rc);
    pthread_mutex_destroy(&preview.state_lock);
    sem_destroy(&preview.ready);
    return result || rc != 0;
}

int jason_camera_stream(const char *root, uint8_t id, int socket_fd)
{
    return run_camera(root, id, NULL, socket_fd);
}

int jason_camera_capture(const char *root, uint8_t id, const char *output)
{
    return run_camera(root, id, output, -1);
}
