#ifndef JASON_CAMERA_BACKEND_H
#define JASON_CAMERA_BACKEND_H

#include <stdint.h>

#define JASON_CAMERA_WIDTH 640
#define JASON_CAMERA_HEIGHT 480
#define JASON_CAMERA_FRAME_SIZE (JASON_CAMERA_WIDTH * JASON_CAMERA_HEIGHT * 3 / 2)
#define JASON_REAR_WIDTH (2 * JASON_CAMERA_WIDTH)
#define JASON_REAR_HEIGHT (2 * JASON_CAMERA_HEIGHT)
#define JASON_REAR_FRAME_SIZE (JASON_REAR_WIDTH * JASON_REAR_HEIGHT * 3 / 2)
#define JASON_CAMERA_PROTOCOL "--hal1-v2"

/* Private protocol over the full-duplex HAL1/worker socket. */
enum jason_focus_mode {
    JASON_FOCUS_FIXED,
    JASON_FOCUS_CONTINUOUS,
    JASON_FOCUS_AUTO,
};

struct jason_focus_area {
    int left, top, right, bottom, weight;
};

enum jason_focus_action {
    JASON_AF_CONFIGURE,
    JASON_AF_START,
    JASON_AF_CANCEL,
    JASON_TAKE_PICTURE,
};

struct jason_camera_command {
    uint32_t action;
    uint32_t request;
    uint32_t mode;
    struct jason_focus_area area;
};

struct jason_frame_status {
    uint32_t focus_request;
    uint32_t focused;
    uint32_t focus_moving;
    /* The VGA payload is followed by a full-size payload for a rear shot. */
    uint32_t picture_request;
};

#define JASON_FOCUS_TIMEOUT_MS 3000

int jason_camera_stream(const char *root, uint8_t id, int socket_fd);
int jason_camera_capture(const char *root, uint8_t id, const char *output);

#endif
