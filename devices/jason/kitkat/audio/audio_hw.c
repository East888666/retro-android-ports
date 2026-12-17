/*
 * Copyright (C) 2011 The Android Open Source Project
 * Copyright (C) 2026 retro-android-ports contributors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#define LOG_TAG "audio.primary.jason"

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <cutils/log.h>
#include <cutils/str_parms.h>
#include <hardware/audio.h>
#include "hyb.h"
#include "speaker_route.h"

#define CARD "sdm660-snd-card"
#define RATE 48000
#define CHANNELS 2
#define PERIOD 1024
#define PERIODS 4
#define FRAME_BYTES (CHANNELS * sizeof(int16_t))
#define ACDB_SPEAKER 15
#define ACDB_RX_APP 69936
/* Xiaomi jason-p-oss msm-pcm-routing-v2.h; live card0 has hwdep135.
 * The stream tuple's fourth word is a backend ID, not an optional pad. */
#define SPEAKER_BACKEND 135

typedef int (*acdb_init_t)(const char *, const char *, int);
/* This Qualcomm entry point is void. Do not read a nonexistent return value. */
typedef void (*acdb_send_t)(int, int, int, int, int);
typedef void (*acdb_deinit_t)(void);

struct jason_output;
struct jason_device {
    struct audio_hw_device hw;
    pthread_mutex_t lock;
    struct mixer *mixer;
    unsigned int card;
    struct jason_output *output;
    void *acdb;
    acdb_init_t acdb_init;
    acdb_send_t acdb_send;
    acdb_deinit_t acdb_deinit;
    int calibrated;
    int app_type_configured;
    int last_error;
    int cleanup_error;
    uint64_t write_errors;
    uint64_t dropped_frames;
};
struct jason_output {
    struct audio_stream_out stream;
    struct jason_device *device;
    struct pcm *pcm;
    struct jason_speaker_route route;
    audio_devices_t routing;
    uint64_t frames;
    long app_cfg[128];
    int app_saved;
};
static const struct pcm_config pcm_config = {
    .channels = CHANNELS, .rate = RATE, .period_size = PERIOD,
    .period_count = PERIODS, .format = PCM_FORMAT_S16_LE,
    .start_threshold = PERIOD, .stop_threshold = PERIOD * PERIODS,
};

static int ensure_card(struct jason_device *d)
{
    FILE *f;
    char line[256];
    unsigned int card;
    if (d->mixer) return 0;
    f = fopen("/proc/asound/cards", "r");
    if (!f) return -errno;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, ": " CARD) && sscanf(line, " %u", &card) == 1) {
            struct mixer *mixer = mixer_open(card);
            if (mixer) { d->card = card; d->mixer = mixer; }
            break;
        }
    }
    fclose(f);
    return d->mixer ? 0 : -ENODEV;
}

static int ensure_acdb(struct jason_device *d)
{
    int r;
    if (d->calibrated) return 0;
    if (!d->acdb) {
        d->acdb = hyb_dlopen("libacdbloader.so", 2);
        if (!d->acdb) {
            ALOGE("stock ACDB loader: %s", hyb_dlerror());
            return -ENOENT;
        }
        d->acdb_init = (acdb_init_t)hyb_dlsym(d->acdb, "acdb_loader_init_v2");
        d->acdb_send = (acdb_send_t)hyb_dlsym(d->acdb, "acdb_loader_send_audio_cal_v3");
        d->acdb_deinit = (acdb_deinit_t)hyb_dlsym(d->acdb, "acdb_loader_deallocate_ACDB");
    }
    if (!d->acdb_init || !d->acdb_send || !d->acdb_deinit) return -ENOSYS;
    r = d->acdb_init(CARD, NULL, 0);
    if (r) { ALOGE("stock ACDB init returned %d", r); return -EIO; }
    d->calibrated = 1;
    /* The loader owns kernel calibration fds until device close. */
    return 0;
}

static int standby_locked(struct jason_output *o)
{
    struct jason_device *d = o->device;
    int r;
    if (o->pcm) { pcm_close(o->pcm); o->pcm = NULL; }
    r = jason_speaker_disable(&o->route);
    if (o->app_saved) {
        struct mixer_ctl *ctl = mixer_get_ctl_by_name(d->mixer, "Audio Stream 0 App Type Cfg");
        int e = ctl ? mixer_ctl_set_array(ctl, o->app_cfg, 128) : -ENODEV;
        if (e && !r) r = e < 0 ? e : -EIO;
        o->app_saved = 0;
    }
    if (r) {
        d->cleanup_error = r;
        ALOGE("route restore failed %d; further starts disabled", r);
    }
    return r;
}

static int start_locked(struct jason_output *o)
{
    struct jason_device *d = o->device;
    struct mixer_ctl *ctl;
    /* pcm_open writes refined period geometry back into this argument. */
    struct pcm_config config = pcm_config;
    long cfg[128] = { ACDB_RX_APP, ACDB_SPEAKER, RATE, SPEAKER_BACKEND, 0 };
    int r;
    if (d->cleanup_error) return d->cleanup_error;
    if (o->routing != AUDIO_DEVICE_OUT_SPEAKER) return -ENOSYS;
    r = ensure_card(d);
    if (r) return r;
    r = ensure_acdb(d);
    if (r) return r;
    ctl = mixer_get_ctl_by_name(d->mixer, "Audio Stream 0 App Type Cfg");
    if (!ctl || mixer_ctl_get_type(ctl) != MIXER_CTL_TYPE_INT ||
        mixer_ctl_get_num_values(ctl) != 128) return -ENODEV;
    r = mixer_ctl_get_array(ctl, o->app_cfg, 128);
    if (r) return -EIO;
    /* The getter only returns the last-selected backend. Never replay a
     * snapshot of some other backend as our speaker rollback. If this
     * primary HAL cannot observe an old speaker tuple, clear only its
     * owned speaker slot on standby; leave the other slot untouched. */
    if (o->app_cfg[3] != SPEAKER_BACKEND) {
        memset(o->app_cfg, 0, sizeof(o->app_cfg));
        o->app_cfg[3] = SPEAKER_BACKEND;
    }
    o->app_saved = 1;
    r = mixer_ctl_set_array(ctl, cfg, 128);
    if (r) goto fail;
    /* Calibration must precede the backend route and PCM open. A void
     * send is not proof of audible output; inspect target DSP logs. */
    d->acdb_send(ACDB_SPEAKER, 1, ACDB_RX_APP, RATE, 0);
    r = jason_speaker_enable(d->mixer, &o->route);
    if (r) goto fail;
    if (!d->app_type_configured) {
        /* The stream's App Type Cfg does not register its bit width.
         * msm_pcm_routing_reg_phy_stream reads that from this global
         * table; an unregistered app can otherwise send width 0 to ADM.
         * This table has a no-op kernel getter, so do not pretend to
         * snapshot/restore it. The primary HAL owns its configuration.
         * The route's busy-owner guard has passed before this write. */
        long types[128] = { 1, ACDB_RX_APP, RATE, 16 };
        ctl = mixer_get_ctl_by_name(d->mixer, "App Type Config");
        if (!ctl || mixer_ctl_get_type(ctl) != MIXER_CTL_TYPE_INT ||
            mixer_ctl_get_num_values(ctl) != 128) {
            r = -ENODEV;
            goto fail;
        }
        r = mixer_ctl_set_array(ctl, types, 128);
        if (r) goto fail;
        d->app_type_configured = 1;
    }
    o->pcm = pcm_open(d->card, 0, PCM_OUT, &config);
    if (!o->pcm || !pcm_is_ready(o->pcm)) {
        ALOGE("PCM open: %s", o->pcm ? pcm_get_error(o->pcm) : "allocation failed");
        r = -EIO;
        goto fail;
    }
    return 0;
fail:
    standby_locked(o);
    return r < 0 ? r : -EIO;
}

static uint32_t stream_rate(const struct audio_stream *s) { (void)s; return RATE; }
static int stream_set_rate(struct audio_stream *s, uint32_t r)
{ (void)s; return r == RATE ? 0 : -EINVAL; }
static size_t stream_size(const struct audio_stream *s) { (void)s; return PERIOD * FRAME_BYTES; }
static audio_channel_mask_t stream_channels(const struct audio_stream *s)
{ (void)s; return AUDIO_CHANNEL_OUT_STEREO; }
static audio_format_t stream_format(const struct audio_stream *s)
{ (void)s; return AUDIO_FORMAT_PCM_16_BIT; }
static int stream_set_format(struct audio_stream *s, audio_format_t f)
{ (void)s; return f == AUDIO_FORMAT_PCM_16_BIT ? 0 : -EINVAL; }
static int stream_standby(struct audio_stream *s)
{
    struct jason_output *o = (struct jason_output *)s;
    int r;
    pthread_mutex_lock(&o->device->lock);
    r = standby_locked(o);
    pthread_mutex_unlock(&o->device->lock);
    return r;
}
static int stream_dump(const struct audio_stream *s, int fd) { (void)s; (void)fd; return 0; }
static int stream_effect(const struct audio_stream *s, effect_handle_t e)
{ (void)s; (void)e; return -ENOSYS; }
static char *stream_get_params(const struct audio_stream *s, const char *keys)
{ (void)s; (void)keys; return strdup(""); }
static int stream_set_params(struct audio_stream *s, const char *text)
{
    struct jason_output *o = (struct jason_output *)s;
    struct str_parms *p = str_parms_create_str(text);
    int value, r = 0;
    if (!p) return -ENOMEM;
    if (str_parms_get_int(p, AUDIO_PARAMETER_STREAM_ROUTING, &value) >= 0) {
        pthread_mutex_lock(&o->device->lock);
        if ((audio_devices_t)value != o->routing) r = standby_locked(o);
        o->routing = (audio_devices_t)value;
        pthread_mutex_unlock(&o->device->lock);
        if (value && value != AUDIO_DEVICE_OUT_SPEAKER && !r) r = -ENOSYS;
    }
    str_parms_destroy(p);
    return r;
}
static uint32_t out_latency(const struct audio_stream_out *s)
{ (void)s; return PERIOD * PERIODS * 1000 / RATE; }
static int out_volume(struct audio_stream_out *s, float l, float r)
{ (void)s; (void)l; (void)r; return -ENOSYS; }
static void pace_failed_write(size_t bytes)
{
    uint64_t frames = bytes / FRAME_BYTES;
    struct timespec delay;
    delay.tv_sec = frames / RATE;
    delay.tv_nsec = (frames % RATE) * 1000000000ULL / RATE;
    while (nanosleep(&delay, &delay) < 0 && errno == EINTR) { }
}
static ssize_t out_write(struct audio_stream_out *s, const void *buffer, size_t bytes)
{
    struct jason_output *o = (struct jason_output *)s;
    struct jason_device *d = o->device;
    int r;
    if ((!buffer && bytes) || bytes % FRAME_BYTES || bytes > INT_MAX) return -EINVAL;
    if (!bytes) return 0;
    pthread_mutex_lock(&d->lock);
    r = o->pcm ? 0 : start_locked(o);
    if (!r && pcm_write(o->pcm, buffer, bytes)) {
        if (d->last_error != -EIO)
            ALOGE("PCM write/prepare: %s", pcm_get_error(o->pcm));
        r = -EIO;
    }
    if (r) {
        if (d->last_error != r) ALOGE("physical speaker write failed: %d", r);
        standby_locked(o);
        ++d->write_errors;
        d->dropped_frames += bytes / FRAME_BYTES;
    } else {
        o->frames += bytes / FRAME_BYTES;
    }
    d->last_error = r;
    pthread_mutex_unlock(&d->lock);
    /* KitKat retires stopped tracks against the HAL byte timeline. Returning
     * only errors freezes it, retains all 32 mixer names and can ultimately
     * abort system_server's AudioTrack. Consume failed buffers in real time
     * after rollback, as ordinary PCM HALs do; never count them as physical
     * output. Keep the error and dropped-frame counters visible in dump(). */
    if (r) pace_failed_write(bytes);
    return (ssize_t)bytes;
}
static int out_position(const struct audio_stream_out *s, uint32_t *frames)
{ (void)s; if (frames) *frames = 0; return -ENOSYS; }
static int out_timestamp(const struct audio_stream_out *s, int64_t *time)
{ (void)s; if (time) *time = 0; return -ENOSYS; }

static int open_output(struct audio_hw_device *hw, audio_io_handle_t handle,
                       audio_devices_t devices, audio_output_flags_t flags,
                       struct audio_config *config, struct audio_stream_out **result)
{
    struct jason_device *d = (struct jason_device *)hw;
    struct jason_output *o;
    (void)handle;
    if (!result) return -EINVAL;
    *result = NULL;
    if (!config) return -EINVAL;
    if ((devices && devices != AUDIO_DEVICE_OUT_SPEAKER) ||
        (flags & ~(AUDIO_OUTPUT_FLAG_PRIMARY | AUDIO_OUTPUT_FLAG_DEEP_BUFFER))) return -ENOSYS;
    if ((config->sample_rate && config->sample_rate != RATE) ||
        (config->channel_mask && config->channel_mask != AUDIO_CHANNEL_OUT_STEREO) ||
        (config->format != AUDIO_FORMAT_DEFAULT && config->format != AUDIO_FORMAT_PCM_16_BIT)) {
        config->sample_rate = RATE;
        config->channel_mask = AUDIO_CHANNEL_OUT_STEREO;
        config->format = AUDIO_FORMAT_PCM_16_BIT;
        return -EINVAL;
    }
    config->sample_rate = RATE;
    config->channel_mask = AUDIO_CHANNEL_OUT_STEREO;
    config->format = AUDIO_FORMAT_PCM_16_BIT;
    o = calloc(1, sizeof(*o));
    if (!o) return -ENOMEM;
    o->device = d;
    o->routing = AUDIO_DEVICE_OUT_SPEAKER;
    o->stream.common.get_sample_rate = stream_rate;
    o->stream.common.set_sample_rate = stream_set_rate;
    o->stream.common.get_buffer_size = stream_size;
    o->stream.common.get_channels = stream_channels;
    o->stream.common.get_format = stream_format;
    o->stream.common.set_format = stream_set_format;
    o->stream.common.standby = stream_standby;
    o->stream.common.dump = stream_dump;
    o->stream.common.set_parameters = stream_set_params;
    o->stream.common.get_parameters = stream_get_params;
    o->stream.common.add_audio_effect = stream_effect;
    o->stream.common.remove_audio_effect = stream_effect;
    o->stream.get_latency = out_latency;
    o->stream.set_volume = out_volume;
    o->stream.write = out_write;
    o->stream.get_render_position = out_position;
    o->stream.get_next_write_timestamp = out_timestamp;
    pthread_mutex_lock(&d->lock);
    if (d->output) { pthread_mutex_unlock(&d->lock); free(o); return -EBUSY; }
    d->output = o;
    pthread_mutex_unlock(&d->lock);
    *result = &o->stream;
    return 0;
}
static void close_output(struct audio_hw_device *hw, struct audio_stream_out *s)
{
    struct jason_device *d = (struct jason_device *)hw;
    struct jason_output *o = (struct jason_output *)s;
    if (!o) return;
    pthread_mutex_lock(&d->lock);
    standby_locked(o);
    d->output = NULL;
    pthread_mutex_unlock(&d->lock);
    free(o);
}
static int init_check(const struct audio_hw_device *d) { (void)d; return 0; }
static int voice_volume(struct audio_hw_device *d, float v) { (void)d; (void)v; return -ENOSYS; }
static int master_volume(struct audio_hw_device *d, float v) { (void)d; (void)v; return -ENOSYS; }
static int get_volume(struct audio_hw_device *d, float *v) { (void)d; if (v) *v = 1; return -ENOSYS; }
static int master_mute(struct audio_hw_device *d, bool v) { (void)d; (void)v; return -ENOSYS; }
static int get_master_mute(struct audio_hw_device *d, bool *v)
{ (void)d; if (v) *v = false; return -ENOSYS; }
static int mode(struct audio_hw_device *d, audio_mode_t v)
{ (void)d; return v == AUDIO_MODE_NORMAL ? 0 : -ENOSYS; }
static int mic_mute(struct audio_hw_device *d, bool v) { (void)d; (void)v; return -ENOSYS; }
static int get_mic_mute(const struct audio_hw_device *d, bool *v)
{ (void)d; if (v) *v = false; return -ENOSYS; }
static int device_params(struct audio_hw_device *d, const char *v) { (void)d; (void)v; return 0; }
static char *get_device_params(const struct audio_hw_device *d, const char *v)
{ (void)d; (void)v; return strdup(""); }
static size_t input_size(const struct audio_hw_device *d, const struct audio_config *c)
{ (void)d; (void)c; return 0; }
static int open_input(struct audio_hw_device *d, audio_io_handle_t h, audio_devices_t v,
                      struct audio_config *c, struct audio_stream_in **s)
{ (void)d; (void)h; (void)v; (void)c; if (s) *s = NULL; return -ENOSYS; }
static void close_input(struct audio_hw_device *d, struct audio_stream_in *s) { (void)d; (void)s; }
static int dump(const struct audio_hw_device *d, int fd)
{
    struct jason_device *dev = (struct jason_device *)d;
    char buffer[256];
    int length;
    size_t offset = 0;
    pthread_mutex_lock(&dev->lock);
    /* KitKat bionic has no dprintf export. Snapshot before blocking I/O. */
    length = snprintf(buffer, sizeof(buffer),
                      "Jason speaker candidate: calibration=%d last_error=%d cleanup_error=%d"
                      " write_errors=%llu dropped_frames=%llu\n",
                      dev->calibrated, dev->last_error, dev->cleanup_error,
                      (unsigned long long)dev->write_errors,
                      (unsigned long long)dev->dropped_frames);
    pthread_mutex_unlock(&dev->lock);
    if (length < 0) return -EIO;
    if ((size_t)length >= sizeof(buffer)) return -EOVERFLOW;
    while (offset < (size_t)length) {
        ssize_t written = write(fd, buffer + offset, (size_t)length - offset);
        if (written < 0) {
            if (errno == EINTR) continue;
            return -errno;
        }
        if (!written) return -EIO;
        offset += (size_t)written;
    }
    return 0;
}
static int close_device(struct hw_device_t *hw)
{
    struct jason_device *d = (struct jason_device *)hw;
    if (d->output) return -EBUSY;
    if (d->calibrated && d->acdb_deinit) d->acdb_deinit();
    /* libhyb intentionally retains mappings; never unload live vendor threads. */
    if (d->mixer) mixer_close(d->mixer);
    pthread_mutex_destroy(&d->lock);
    free(d);
    return 0;
}
static int open_device(const struct hw_module_t *module, const char *name, struct hw_device_t **result)
{
    struct jason_device *d;
    if (!result) return -EINVAL;
    *result = NULL;
    if (!name || strcmp(name, AUDIO_HARDWARE_INTERFACE)) return -EINVAL;
    d = calloc(1, sizeof(*d));
    if (!d) return -ENOMEM;
    if (pthread_mutex_init(&d->lock, NULL)) { free(d); return -ENOMEM; }
    d->hw.common.tag = HARDWARE_DEVICE_TAG;
    d->hw.common.version = AUDIO_DEVICE_API_VERSION_2_0;
    d->hw.common.module = (struct hw_module_t *)module;
    d->hw.common.close = close_device;
    d->hw.init_check = init_check;
    d->hw.set_voice_volume = voice_volume;
    d->hw.set_master_volume = master_volume;
    d->hw.get_master_volume = get_volume;
    d->hw.set_master_mute = master_mute;
    d->hw.get_master_mute = get_master_mute;
    d->hw.set_mode = mode;
    d->hw.set_mic_mute = mic_mute;
    d->hw.get_mic_mute = get_mic_mute;
    d->hw.set_parameters = device_params;
    d->hw.get_parameters = get_device_params;
    d->hw.get_input_buffer_size = input_size;
    d->hw.open_output_stream = open_output;
    d->hw.close_output_stream = close_output;
    d->hw.open_input_stream = open_input;
    d->hw.close_input_stream = close_input;
    d->hw.dump = dump;
    *result = &d->hw.common;
    return 0;
}
static struct hw_module_methods_t methods = { .open = open_device };
struct audio_module HAL_MODULE_INFO_SYM = { .common = {
    .tag = HARDWARE_MODULE_TAG,
    .module_api_version = AUDIO_MODULE_API_VERSION_0_1,
    .hal_api_version = HARDWARE_HAL_API_VERSION,
    .id = AUDIO_HARDWARE_MODULE_ID,
    .name = "Jason stock-calibrated PCM speaker (experimental)",
    .author = "retro-android-ports",
    .methods = &methods,
}};
