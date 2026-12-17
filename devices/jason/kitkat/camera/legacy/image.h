#ifndef JASON_CAMERA_IMAGE_H
#define JASON_CAMERA_IMAGE_H

#include <stddef.h>
#include <stdint.h>

void jason_camera_rgba(const uint8_t *nv21, uint8_t *rgba, int stride);
int jason_camera_jpeg(const uint8_t *nv21, int width, int height, int quality, int rotation,
                      uint8_t **bytes, size_t *size);

#endif
