#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <jpeglib.h>
#include "backend.h"
#include "image.h"

#define WIDTH JASON_CAMERA_WIDTH
#define HEIGHT JASON_CAMERA_HEIGHT

static uint8_t clamp_rgb(int channel)
{
    if (channel < 0)
        return 0;
    if (channel > 255)
        return 255;
    return channel;
}

void jason_camera_rgba(const uint8_t *nv21, uint8_t *rgba, int stride)
{
    int x, y;
    for (y = 0; y < HEIGHT; y++) {
        const uint8_t *luma = nv21 + y * WIDTH;
        const uint8_t *chroma = nv21 + WIDTH * HEIGHT + y / 2 * WIDTH;
        uint8_t *pixel = rgba + y * stride * 4;
        for (x = 0; x < WIDTH; x += 2) {
            int v = chroma[x] - 128, u = chroma[x + 1] - 128;
            int r = 409 * v + 128, g = -100 * u - 208 * v + 128, b = 516 * u + 128;
            int i;
            for (i = 0; i < 2; i++) {
                int l = 298 * (luma[x + i] - 16);
                *pixel++ = clamp_rgb((l + r) >> 8);
                *pixel++ = clamp_rgb((l + g) >> 8);
                *pixel++ = clamp_rgb((l + b) >> 8);
                *pixel++ = 255;
            }
        }
    }
}

struct jpeg_output {
    struct jpeg_destination_mgr destination;
    struct jpeg_error_mgr errors;
    struct jpeg_compress_struct encoder;
    jmp_buf abort;
    uint8_t *bytes;
    size_t capacity;
};

static void jpeg_failure(j_common_ptr encoder)
{
    struct jpeg_output *output = encoder->client_data;
    longjmp(output->abort, 1);
}

static void jpeg_begin(j_compress_ptr encoder)
{
    struct jpeg_output *output = encoder->client_data;
    output->destination.next_output_byte = output->bytes;
    output->destination.free_in_buffer = output->capacity;
}

static boolean jpeg_grow(j_compress_ptr encoder)
{
    struct jpeg_output *output = encoder->client_data;
    size_t new_capacity = output->capacity * 2;
    uint8_t *bytes = realloc(output->bytes, new_capacity);
    if (!bytes)
        jpeg_failure((j_common_ptr)encoder);
    output->bytes = bytes;
    output->destination.next_output_byte = bytes + output->capacity;
    output->destination.free_in_buffer = new_capacity - output->capacity;
    output->capacity = new_capacity;
    return TRUE;
}

static void jpeg_end(j_compress_ptr encoder)
{
    (void)encoder;
}

static void exif_rotation(j_compress_ptr encoder, int rotation)
{
    /* One little-endian TIFF IFD with the EXIF orientation tag. */
    uint8_t exif[] = {
        'E','x','i','f',0,0, 'I','I',42,0,8,0,0,0,
        1,0, 0x12,1,3,0,1,0,0,0, 1,0,0,0, 0,0,0,0,
    };
    switch (rotation) {
    case 90: exif[24] = 6; break;
    case 180: exif[24] = 3; break;
    case 270: exif[24] = 8; break;
    }
    jpeg_write_marker(encoder, JPEG_APP0 + 1, exif, sizeof(exif));
}

int jason_camera_jpeg(const uint8_t *nv21, int width, int height, int quality, int rotation,
                      uint8_t **bytes, size_t *size)
{
    struct jpeg_output *output = calloc(1, sizeof(*output));
    struct jpeg_compress_struct *encoder;
    uint8_t row[width * 3];
    int line, x;
    if (!output)
        return -1;
    output->capacity = 32768;
    output->bytes = malloc(output->capacity);
    if (!output->bytes) {
        free(output);
        return -1;
    }
    encoder = &output->encoder;
    encoder->client_data = output;
    encoder->err = jpeg_std_error(&output->errors);
    output->errors.error_exit = jpeg_failure;
    if (setjmp(output->abort)) {
        jpeg_destroy_compress(encoder);
        free(output->bytes);
        free(output);
        return -1;
    }
    jpeg_create_compress(encoder);
    output->destination.init_destination = jpeg_begin;
    output->destination.empty_output_buffer = jpeg_grow;
    output->destination.term_destination = jpeg_end;
    encoder->dest = &output->destination;
    encoder->image_width = width;
    encoder->image_height = height;
    encoder->input_components = 3;
    encoder->in_color_space = JCS_YCbCr;
    jpeg_set_defaults(encoder);
    jpeg_set_quality(encoder, quality, TRUE);
    jpeg_start_compress(encoder, TRUE);
    exif_rotation(encoder, rotation);
    for (line = 0; line < height; line++) {
        const uint8_t *luma = nv21 + line * width;
        const uint8_t *chroma = nv21 + width * height + line / 2 * width;
        JSAMPROW rows[] = { row };
        for (x = 0; x < width; x++) {
            row[3 * x] = clamp_rgb((298 * (luma[x] - 16) + 128) >> 8);
            row[3 * x + 1] = clamp_rgb(128 + (291 * (chroma[(x & ~1) + 1] - 128) >> 8));
            row[3 * x + 2] = clamp_rgb(128 + (291 * (chroma[x & ~1] - 128) >> 8));
        }
        jpeg_write_scanlines(encoder, rows, 1);
    }
    jpeg_finish_compress(encoder);
    *bytes = output->bytes;
    *size = output->capacity - output->destination.free_in_buffer;
    jpeg_destroy_compress(encoder);
    free(output);
    return 0;
}
