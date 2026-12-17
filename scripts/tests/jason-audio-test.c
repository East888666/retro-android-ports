/* Execute the real HAL with KitKat's own public audio/tinyalsa headers.
 * Only hardware, filesystem and vendor-loader boundaries are mocked.
 */
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#include <hardware/audio.h>
#include <cutils/str_parms.h>
#include <tinyalsa/asoundlib.h>

static int card_present = 1;
static int dump_write_case, dump_write_calls;
static ssize_t fixture_write(int fd, const void *buffer, size_t count)
{
    ++dump_write_calls;
    if (dump_write_case == 1) {
        if (dump_write_calls == 1) { errno = EINTR; return -1; }
        if (count > 3) count = 3;
    }
    if (dump_write_case == 2) { errno = EBADF; return -1; }
    if (dump_write_case == 3) return 0;
    return write(fd, buffer, count);
}
/* Logging is the only Android userspace boundary needed by this host test. */
int __android_log_print(int priority, const char *tag, const char *format, ...)
{ (void)priority; (void)tag; (void)format; return 0; }
static FILE *fixture_fopen(const char *path, const char *mode)
{
    FILE *f;
    assert(!strcmp(path, "/proc/asound/cards"));
    assert(!strcmp(mode, "r"));
    f = tmpfile();
    assert(f);
    fputs(card_present ? " 2 [sdm660sndcard ]: sdm660-snd-card - sdm660-snd-card\n" : "--- no soundcards ---\n", f);
    rewind(f);
    return f;
}
#define fopen fixture_fopen
/* Modern host libc must not hide these missing KitKat interfaces. */
#pragma GCC poison dprintf vdprintf
#define write(fd, buffer, count) fixture_write(fd, buffer, count)
static int fixture_nanosleep(const struct timespec *, struct timespec *);
#define nanosleep fixture_nanosleep
#include "audio_hw.c"
#undef nanosleep
#undef write
#undef fopen
#include "speaker_route.c"

static int sleeps, sleep_eintr;
static uint64_t slept_ns;
static pthread_mutex_t *sleep_lock;
static int fixture_nanosleep(const struct timespec *request, struct timespec *remaining)
{
    uint64_t ns;
    assert(request->tv_sec >= 0 && request->tv_nsec >= 0 && request->tv_nsec < 1000000000L);
    if (sleep_lock) {
        assert(pthread_mutex_trylock(sleep_lock) == 0);
        assert(pthread_mutex_unlock(sleep_lock) == 0);
    }
    ns = (uint64_t)request->tv_sec * 1000000000ULL + request->tv_nsec;
    ++sleeps;
    if (sleep_eintr) {
        --sleep_eintr;
        slept_ns += ns - ns / 2;
        remaining->tv_sec = (ns / 2) / 1000000000ULL;
        remaining->tv_nsec = (ns / 2) % 1000000000ULL;
        errno = EINTR;
        return -1;
    }
    slept_ns += ns;
    return 0;
}
/* A valid PCM buffer must advance KitKat's retirement timeline after a
 * paced drop. Hardware errors and physical-frame counts remain truthful. */
static int failed_write(struct audio_stream_out *s, const void *data, size_t bytes)
{
    struct jason_output *o = (struct jason_output *)s;
    struct jason_device *d = o->device;
    uint64_t frames = o->frames, dropped = d->dropped_frames, errors = d->write_errors;
    uint64_t before = slept_ns;
    int calls = sleeps;
    sleep_lock = &d->lock;
    assert(s->write(s, data, bytes) == (ssize_t)bytes);
    sleep_lock = NULL;
    assert(sleeps == calls + 1);
    assert(slept_ns - before == (bytes / FRAME_BYTES) * 1000000000ULL / RATE);
    assert(o->frames == frames);
    assert(d->write_errors == errors + 1 && d->dropped_frames == dropped + bytes / FRAME_BYTES);
    assert(d->last_error < 0);
    return d->last_error;
}

struct mixer_ctl { unsigned int index; int value; };
struct mixer { int unused; };
struct pcm { int unused; };
struct str_parms { char *text; };
static struct mixer fake_mixer;
static struct pcm fake_pcm;
static struct mixer_ctl ctls[JASON_SPEAKER_CONTROLS + 2];
static long app[128];
static long other_app[128];
static int last_backend;
static long app_types[128];
static int missing_types, fail_types, type_writes;
static int missing = -1, fail_write = -1, restore_fail = -1;
static int pcm_fail, write_fail, cal_fail, symbol_fail;
static int opens, closes, writes, calibrations, sends, deallocs, route_writes;
static int saved[JASON_SPEAKER_CONTROLS];

struct mixer *mixer_open(unsigned int card) { assert(card == 2); return &fake_mixer; }
void mixer_close(struct mixer *m) { assert(m == &fake_mixer); }
struct mixer_ctl *mixer_get_ctl_by_name(struct mixer *m, const char *name)
{
    unsigned int i;
    assert(m == &fake_mixer);
    if (!strcmp(name, "Audio Stream 0 App Type Cfg")) return &ctls[JASON_SPEAKER_CONTROLS];
    if (!strcmp(name, "App Type Config")) return missing_types ? NULL : &ctls[JASON_SPEAKER_CONTROLS + 1];
    for (i = 0; i < JASON_SPEAKER_CONTROLS; i++)
        if (!strcmp(name, settings[i].name)) return (int)i == missing ? NULL : &ctls[i];
    return NULL;
}
unsigned int mixer_ctl_get_num_values(struct mixer_ctl *c)
{ return c->index >= JASON_SPEAKER_CONTROLS ? 128 : 1; }
enum mixer_ctl_type mixer_ctl_get_type(struct mixer_ctl *c)
{
    if (c->index >= JASON_SPEAKER_CONTROLS) return MIXER_CTL_TYPE_INT;
    return settings[c->index].text ? MIXER_CTL_TYPE_ENUM : MIXER_CTL_TYPE_INT;
}
unsigned int mixer_ctl_get_num_enums(struct mixer_ctl *c) { (void)c; return 2; }
const char *mixer_ctl_get_enum_string(struct mixer_ctl *c, unsigned int id)
{ return id == 0 ? "original" : settings[c->index].text; }
int mixer_ctl_get_value(struct mixer_ctl *c, unsigned int id) { assert(id == 0); return c->value; }
int mixer_ctl_set_value(struct mixer_ctl *c, unsigned int id, int v)
{
    assert(id == 0);
    c->value = v;
    ++route_writes;
    if ((int)c->index == fail_write) { fail_write = -1; return -EIO; }
    if ((int)c->index == restore_fail && v == saved[c->index]) return -EIO;
    return 0;
}
int mixer_ctl_set_enum_by_string(struct mixer_ctl *c, const char *v)
{ assert(!strcmp(v, settings[c->index].text)); return mixer_ctl_set_value(c, 0, 1); }
int mixer_ctl_get_array(struct mixer_ctl *c, void *p, size_t n)
{
    assert(c->index == JASON_SPEAKER_CONTROLS && n == 128);
    memcpy(p, last_backend == SPEAKER_BACKEND ? app : other_app, sizeof(app));
    return 0;
}
int mixer_ctl_set_array(struct mixer_ctl *c, const void *p, size_t n)
{
    assert(n == 128);
    if (c->index == JASON_SPEAKER_CONTROLS + 1) {
        ++type_writes;
        if (fail_types) return -EIO;
        memcpy(app_types, p, sizeof(app_types));
        return 0;
    }
    assert(c->index == JASON_SPEAKER_CONTROLS);
    assert(((const long *)p)[3] == SPEAKER_BACKEND);
    last_backend = SPEAKER_BACKEND;
    memcpy(app, p, sizeof(app)); return 0;
}
struct pcm *pcm_open(unsigned int card, unsigned int device, unsigned int flags, struct pcm_config *config)
{
    assert(card == 2 && device == 0 && flags == PCM_OUT);
    assert(config->rate == 48000 && config->channels == 2 && config->format == PCM_FORMAT_S16_LE);
    assert(config->period_size == PERIOD && config->period_count == PERIODS);
    /* KitKat pcm.c:678-679 writes the hardware-refined geometry back.
     * Exercise those stores; a read-only defaults pointer must fault. */
    config->period_size += 128;
    config->period_count += 1;
    assert(calibrations && sends);
    assert(ctls[JASON_SPEAKER_CONTROLS-1].value == 1);
    /* Qualcomm's global app table supplies ADM's bit width separately
     * from the per-stream table. Missing registration must fail here. */
    assert(app_types[0] == 1 && app_types[1] == ACDB_RX_APP);
    assert(app_types[2] == RATE && app_types[3] == 16);
    assert(app[0] == ACDB_RX_APP && app[1] == ACDB_SPEAKER && app[2] == RATE);
    assert(app[3] == 135 && app[4] == 0);
    ++opens;
    return &fake_pcm;
}
int pcm_is_ready(struct pcm *p) { assert(p == &fake_pcm); return !pcm_fail; }
const char *pcm_get_error(struct pcm *p) { (void)p; return "fixture"; }
int pcm_close(struct pcm *p) { assert(p == &fake_pcm); ++closes; return 0; }
int pcm_write(struct pcm *p, const void *data, unsigned int bytes)
{ assert(p == &fake_pcm && data && bytes); ++writes; return write_fail ? -1 : 0; }
static int cal_init(const char *card, const char *cvd, int flag)
{ assert(!strcmp(card, CARD) && !cvd && !flag); ++calibrations; return cal_fail; }
static void send_cal(int id, int type, int app_type, int rate, int index)
{ assert(id == 15 && type == 1 && app_type == 69936 && rate == 48000 && index == 0); ++sends; }
static void dealloc(void) { ++deallocs; }
void *hyb_dlopen(const char *name, int flags)
{ assert(!strcmp(name, "libacdbloader.so") && flags == 2); return &fake_mixer; }
void *hyb_dlsym(void *p, const char *name)
{
    assert(p == &fake_mixer);
    if (symbol_fail) return NULL;
    if (!strcmp(name, "acdb_loader_init_v2")) return (void *)cal_init;
    if (!strcmp(name, "acdb_loader_send_audio_cal_v3")) return (void *)send_cal;
    if (!strcmp(name, "acdb_loader_deallocate_ACDB")) return (void *)dealloc;
    assert(0); return NULL;
}
const char *hyb_dlerror(void) { return "fixture"; }
struct str_parms *str_parms_create_str(const char *text)
{ struct str_parms *p = malloc(sizeof(*p)); assert(p); p->text = strdup(text); return p; }
void str_parms_destroy(struct str_parms *p) { free(p->text); free(p); }
int str_parms_get_int(struct str_parms *p, const char *key, int *v)
{ assert(!strcmp(key, "routing")); return sscanf(p->text, "routing=%d", v) == 1 ? 0 : -ENOENT; }

static void reset(void)
{
    unsigned int i;
    for (i = 0; i < JASON_SPEAKER_CONTROLS + 2; i++) { ctls[i].index = i; ctls[i].value = 0; }
    for (i = 0; i < JASON_SPEAKER_CONTROLS; i++) saved[i] = ctls[i].value;
    memset(app, 0, sizeof(app));
    app[3] = SPEAKER_BACKEND;
    memset(other_app, 0, sizeof(other_app));
    other_app[0] = 1234; other_app[1] = 5678; other_app[2] = 48000;
    last_backend = 0;
    memset(app_types, 0, sizeof(app_types));
    missing_types = fail_types = type_writes = 0;
    missing = fail_write = restore_fail = -1;
    pcm_fail = write_fail = cal_fail = symbol_fail = 0;
    opens = closes = writes = calibrations = sends = deallocs = route_writes = 0;
    card_present = 1;
}
static void restored(void)
{
    unsigned int i;
    for (i = 0; i < JASON_SPEAKER_CONTROLS; i++) assert(ctls[i].value == saved[i]);
    for (i = 0; i < 128; i++) assert(app[i] == (i == 3 ? SPEAKER_BACKEND : 0));
    assert(other_app[0] == 1234 && other_app[1] == 5678 && other_app[2] == 48000 && !other_app[3]);
}
static struct audio_hw_device *device(void)
{
    struct hw_device_t *d = NULL;
    assert(HAL_MODULE_INFO_SYM.common.methods->open(&HAL_MODULE_INFO_SYM.common, AUDIO_HARDWARE_INTERFACE, &d) == 0);
    assert(d && d->version == AUDIO_DEVICE_API_VERSION_2_0);
    return (struct audio_hw_device *)d;
}
static struct audio_stream_out *output(struct audio_hw_device *d)
{
    struct audio_config c = { 0 };
    struct audio_stream_out *s = NULL;
    assert(d->open_output_stream(d, 1, AUDIO_DEVICE_OUT_SPEAKER, AUDIO_OUTPUT_FLAG_PRIMARY, &c, &s) == 0);
    assert(s && c.sample_rate == 48000 && c.channel_mask == AUDIO_CHANNEL_OUT_STEREO);
    return s;
}
static void test_dump(struct audio_hw_device *d)
{
    struct jason_device *dev = (struct jason_device *)d;
    const char expected[] = "Jason speaker candidate: calibration=1 last_error=-2147483648 cleanup_error=2147483647 write_errors=18446744073709551615 dropped_frames=18446744073709551615\n";
    char buffer[256];
    int mode;
    dev->calibrated = 1;
    dev->last_error = INT_MIN;
    dev->cleanup_error = INT_MAX;
    dev->write_errors = dev->dropped_frames = UINT64_MAX;
    for (mode = 0; mode <= 3; ++mode) {
        FILE *f = tmpfile();
        size_t length;
        assert(f);
        dump_write_case = mode; dump_write_calls = 0;
        assert(d->dump(d, fileno(f)) == (mode == 2 ? -EBADF : mode == 3 ? -EIO : 0));
        assert(dump_write_calls > 0);
        if (mode == 1) assert(dump_write_calls > 2);
        rewind(f);
        length = fread(buffer, 1, sizeof(buffer), f);
        if (mode < 2) {
            assert(length == strlen(expected));
            assert(!memcmp(buffer, expected, length));
        } else assert(length == 0);
        assert(pthread_mutex_trylock(&dev->lock) == 0);
        assert(pthread_mutex_unlock(&dev->lock) == 0);
        fclose(f);
    }
    dev->calibrated = dev->last_error = dev->cleanup_error = 0;
    dev->write_errors = dev->dropped_frames = 0;
    dump_write_case = dump_write_calls = 0;
}
int main(void)
{
    struct audio_hw_device *d;
    struct audio_stream_out *s, *other;
    struct audio_config c = { 0 };
    struct audio_stream_in *in = (void *)1;
    short samples[2048] = { 0 };
    unsigned int i;
    /* Missing controls never cause a partially configured speaker. */
    for (i = 0; i < JASON_SPEAKER_CONTROLS; ++i) {
        struct jason_speaker_route route = { 0 };
        reset(); missing = i;
        assert(jason_speaker_enable(&fake_mixer, &route) == -ENODEV);
        assert(!route_writes); restored();
    }
    /* A crash can leave this connection on. Do not steal/reset it. */
    {
        struct jason_speaker_route route = { 0 };
        reset(); ctls[JASON_SPEAKER_CONTROLS - 1].value = 1;
        assert(jason_speaker_enable(&fake_mixer, &route) == -EBUSY);
        assert(!route_writes && !route.touched);
        assert(ctls[JASON_SPEAKER_CONTROLS - 1].value == 1);
    }
    /* A failing write may mutate; every position must still roll back. */
    for (i = 0; i < JASON_SPEAKER_CONTROLS; ++i) {
        struct jason_speaker_route route = { 0 };
        reset(); fail_write = i;
        assert(jason_speaker_enable(&fake_mixer, &route) == -EIO);
        assert(!route.touched); restored();
    }
    reset(); d = device();
    s = output(d);
    ctls[JASON_SPEAKER_CONTROLS - 1].value = 1;
    assert(failed_write(s, samples, sizeof(samples)) == -EBUSY);
    assert(!opens && !type_writes && !route_writes);
    d->close_output_stream(d, s);
    assert(!d->common.close(&d->common));
    reset(); d = device();
    test_dump(d);
    assert(d->init_check(d) == 0);
    c.sample_rate = 44100;
    other = (void *)1;
    assert(d->open_output_stream(d, 1, AUDIO_DEVICE_OUT_SPEAKER, 0, &c, &other) == -EINVAL && !other);
    assert(c.sample_rate == 48000);
    s = output(d);
    assert(d->open_output_stream(d, 1, AUDIO_DEVICE_OUT_SPEAKER, 0, &c, &other) == -EBUSY);
    assert(d->open_input_stream(d, 1, AUDIO_DEVICE_IN_BUILTIN_MIC, &c, &in) == -ENOSYS && !in);
    assert(d->set_mode(d, AUDIO_MODE_IN_CALL) == -ENOSYS);
    card_present = 0;
    assert(failed_write(s, samples, sizeof(samples)) == -ENODEV && !opens);
    card_present = 1; cal_fail = -1;
    assert(failed_write(s, samples, sizeof(samples)) == -EIO && !opens && !route_writes);
    cal_fail = 0;
    assert(s->write(s, samples, sizeof(samples)) == sizeof(samples));
    assert(opens == 1 && writes == 1 && app[0] == ACDB_RX_APP && app[1] == 15);
    assert(type_writes == 1);
    assert(s->common.standby(&s->common) == 0 && closes == 1);
    restored();
    assert(s->common.set_parameters(&s->common, "routing=4") == -ENOSYS);
    assert(failed_write(s, samples, sizeof(samples)) == -ENOSYS);
    assert(s->common.set_parameters(&s->common, "routing=2") == 0);
    pcm_fail = 1;
    assert(failed_write(s, samples, sizeof(samples)) == -EIO);
    restored();
    pcm_fail = 0; write_fail = 1;
    assert(failed_write(s, samples, sizeof(samples)) == -EIO);
    restored();
    write_fail = 0;
    assert(s->write(s, samples, sizeof(samples)) == sizeof(samples));
    assert(type_writes == 1);
    d->close_output_stream(d, s); restored();
    assert(d->common.close(&d->common) == 0 && deallocs == 1);
    reset(); d = device(); s = output(d); symbol_fail = 1;
    assert(failed_write(s, samples, sizeof(samples)) == -ENOSYS && !opens && !route_writes);
    d->close_output_stream(d, s); assert(!d->common.close(&d->common));
    for (i = 0; i < 2; ++i) {
        reset(); d = device(); s = output(d);
        missing_types = !i; fail_types = i;
        assert(failed_write(s, samples, sizeof(samples)) == (i ? -EIO : -ENODEV));
        assert(!opens); restored();
        missing_types = fail_types = 0;
        assert(s->write(s, samples, sizeof(samples)) == sizeof(samples));
        assert(type_writes == (i ? 2 : 1));
        d->close_output_stream(d, s); restored();
        assert(!d->common.close(&d->common));
    }
    reset(); d = device(); s = output(d);
    {
        long previous[128];
        app[0] = 2345; app[1] = 6789; app[2] = 44100;
        memcpy(previous, app, sizeof(app)); last_backend = SPEAKER_BACKEND;
        assert(s->write(s, samples, sizeof(samples)) == sizeof(samples));
        assert(s->common.standby(&s->common) == 0);
        assert(!memcmp(previous, app, sizeof(app)));
        d->close_output_stream(d, s);
        assert(!d->common.close(&d->common));
    }
    reset(); d = device(); s = output(d);
    assert(s->write(s, samples, sizeof(samples)) == sizeof(samples));
    restore_fail = 0;
    assert(s->common.standby(&s->common) == -EIO);
    assert(failed_write(s, samples, sizeof(samples)) == -EIO && opens == 1);
    d->close_output_stream(d, s); assert(!d->common.close(&d->common));
    /* Repeated PCM errors must remain paced and roll back their route.
     * Recovery advances physical frames; dropped frames never do. */
    reset(); d = device(); s = output(d); write_fail = 1;
    for (i = 0; i < 80; ++i) {
        assert(failed_write(s, samples, sizeof(samples)) == -EIO);
        restored();
    }
    assert(((struct jason_output *)s)->frames == 0);
    write_fail = 0;
    {
        int before = sleeps;
        assert(s->write(s, samples, sizeof(samples)) == sizeof(samples));
        assert(sleeps == before && ((struct jason_output *)s)->frames == sizeof(samples) / FRAME_BYTES);
        assert(((struct jason_device *)d)->last_error == 0);
        assert(s->write(s, NULL, sizeof(samples)) == -EINVAL);
        assert(s->write(s, samples, 3) == -EINVAL);
        assert(s->write(s, samples, (size_t)INT_MAX + 1) == -EINVAL);
        assert(s->write(s, NULL, 0) == 0 && sleeps == before);
    }
    d->close_output_stream(d, s); assert(!d->common.close(&d->common));
    /* A signal preserves the unexpired portion, including >1s buffers. */
    {
        uint64_t before = slept_ns;
        int calls = sleeps;
        sleep_eintr = 1;
        pace_failed_write(FRAME_BYTES * (RATE + 123));
        assert(sleeps == calls + 2 && !sleep_eintr);
        assert(slept_ns - before == (RATE + 123ULL) * 1000000000ULL / RATE);
    }
    puts("PASS actual KitKat HAL: paced drops/unlocked wait/EINTR/recovery/80 failures/physical-vs-dropped counters, INT4 backend135, target-slot restore/idle cleanup without touching other backend, global app/rate/16-bit registration before PCM, failed/missing-table rollback/retry, register once, writable PCM refinement/reopen, dump bytes/short writes/EINTR/errors, busy-route ownership, route preflight/rollback, late card, ACDB ordering/failure, PCM failure, policy/ABI, standby and cleanup latch");
    return 0;
}
