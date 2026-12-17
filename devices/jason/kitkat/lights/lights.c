/* SPDX-License-Identifier: Apache-2.0 */
/* KitKat backlight HAL for Xiaomi Mi Note 3 (jason).
 *
 * Read-only target inspection, 2026-12-05: lcd-backlight max_brightness
 * is 4095. Use the MDSS node only; maple's separate WLED writes have not
 * been verified on jason. No sensor, button or notification LED is claimed.
 */
#define LOG_TAG "lights.jason"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <cutils/log.h>
#include <hardware/lights.h>

static const char brightness_path[] =
        "/sys/class/leds/lcd-backlight/brightness";
static const char maximum_path[] =
        "/sys/class/leds/lcd-backlight/max_brightness";
static pthread_mutex_t light_lock = PTHREAD_MUTEX_INITIALIZER;

struct jason_light {
    struct light_device_t device;
    int maximum;
};

static int read_maximum(void)
{
    char text[32], *end;
    long value;
    ssize_t count;
    int saved_errno;
    int fd = open(maximum_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -errno;
    do {
        count = read(fd, text, sizeof(text) - 1);
    } while (count < 0 && errno == EINTR);
    saved_errno = errno;
    close(fd);
    if (count < 0) return -saved_errno;
    if (count == 0 || count == (ssize_t)sizeof(text) - 1) return -EINVAL;
    text[count] = '\0';
    errno = 0;
    value = strtol(text, &end, 10);
    if (end == text || errno == ERANGE || value <= 0 || value > INT_MAX)
        return -EINVAL;
    while (isspace((unsigned char)*end)) ++end;
    if (*end) return -EINVAL;
    return (int)value;
}

static int write_brightness(int value)
{
    char text[32];
    ssize_t count;
    int saved_errno;
    int length = snprintf(text, sizeof(text), "%d\n", value);
    int fd = open(brightness_path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return -errno;
    do {
        count = write(fd, text, length);
    } while (count < 0 && errno == EINTR);
    saved_errno = errno;
    close(fd);
    if (count < 0) return -saved_errno;
    /* A sysfs attribute takes one complete write; do not retry a suffix. */
    return count == length ? 0 : -EIO;
}

static int set_backlight(struct light_device_t *device,
                         const struct light_state_t *state)
{
    const struct jason_light *light = (const struct jason_light *)device;
    unsigned int color, brightness;
    int value, result;
    if (!device || !state) return -EINVAL;
    if (state->flashMode != LIGHT_FLASH_NONE) return -ENOSYS;
    /* KitKat lights.h's luminance formula ignores the alpha byte. */
    color = state->color;
    brightness = (77 * ((color >> 16) & 255) +
                  150 * ((color >> 8) & 255) + 29 * (color & 255)) >> 8;
    value = (int)(((int64_t)brightness * light->maximum + 127) / 255);
    if (brightness && !value) value = 1;
    pthread_mutex_lock(&light_lock);
    result = write_brightness(value);
    pthread_mutex_unlock(&light_lock);
    if (result) ALOGE("backlight write failed: %s", strerror(-result));
    return result;
}

static int close_light(struct hw_device_t *device)
{
    free(device);
    return 0;
}

static int open_light(const struct hw_module_t *module, const char *name,
                      struct hw_device_t **device)
{
    struct jason_light *light;
    int maximum;
    if (!device) return -EINVAL;
    *device = NULL;
    if (!module || !name || strcmp(name, LIGHT_ID_BACKLIGHT)) return -EINVAL;
    maximum = read_maximum();
    if (maximum < 0) {
        ALOGE("cannot read backlight maximum: %s", strerror(-maximum));
        return maximum;
    }
    /* Opening the HAL never changes brightness. Permissions come from init. */
    if (access(brightness_path, W_OK)) {
        int result = -errno;
        ALOGE("backlight is not writable: %s", strerror(-result));
        return result;
    }
    light = calloc(1, sizeof(*light));
    if (!light) return -ENOMEM;
    light->maximum = maximum;
    light->device.common.tag = HARDWARE_DEVICE_TAG;
    light->device.common.version = 0;
    light->device.common.module = (struct hw_module_t *)module;
    light->device.common.close = close_light;
    light->device.set_light = set_backlight;
    *device = &light->device.common;
    return 0;
}

static struct hw_module_methods_t light_methods = {
    .open = open_light,
};

struct hw_module_t HAL_MODULE_INFO_SYM = {
    .tag = HARDWARE_MODULE_TAG,
    .module_api_version = HARDWARE_MODULE_API_VERSION(1, 0),
    .hal_api_version = HARDWARE_HAL_API_VERSION,
    .id = LIGHTS_HARDWARE_MODULE_ID,
    .name = "Jason KitKat backlight",
    .author = "retro-android-ports",
    .methods = &light_methods,
};
