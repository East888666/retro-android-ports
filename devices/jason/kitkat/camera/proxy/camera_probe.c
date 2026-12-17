/* Test sensor enumeration and open/close through the donor interface in a separate process. */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../../hyb/hyb.h"

#define INTERFACE_PATH "/vendor/lib/libmmcamera_interface.so"

typedef uint8_t (*get_num_of_cameras_fn)(void);

/* ARM32 prefix from Jason's QCamera2 interface, verified against the donor.
 * KitKat's in-tree camera_open has a different return type. */
struct camera_event;
typedef void (*camera_event_fn)(uint32_t, struct camera_event *, void *);
struct camera_ops {
    int32_t (*query_capability)(uint32_t);
    int32_t (*register_event_notify)(uint32_t, camera_event_fn, void *);
    int32_t (*close_camera)(uint32_t);
};
struct camera_handle {
    uint32_t id;
    const struct camera_ops *ops;
};
typedef int32_t (*camera_open_fn)(uint8_t, struct camera_handle **);

static int probe_open_close(void *interface, uint8_t id)
{
    struct camera_handle *camera = NULL;
    camera_open_fn camera_open = (camera_open_fn)hyb_dlsym(interface, "camera_open");
    int32_t status;

    if (camera_open == NULL) {
        const char *error = hyb_dlerror();
        fprintf(stderr, "Camera open symbol lookup failed: %s\n", error ? error : "unknown error");
        return 1;
    }
    printf("Opening camera %u\n", (unsigned int)id);
    status = camera_open(id, &camera);
    printf("Camera %u open status: %d\n", (unsigned int)id, status);
    if (status != 0 || camera == NULL || camera->ops == NULL ||
        camera->ops->close_camera == NULL) {
        return 1;
    }
    status = camera->ops->close_camera(camera->id);
    printf("Camera %u close status: %d\n", (unsigned int)id, status);
    return status != 0;
}

int main(int argc, char **argv)
{
    struct stat root;
    void *interface;
    get_num_of_cameras_fn get_num_of_cameras;
    const char *error;
    unsigned int count;
    unsigned long id = 0;
    int result;

    if (argc < 2 || argc > 3 || argv[1][0] != '/' ||
        stat(argv[1], &root) != 0 || !S_ISDIR(root.st_mode)) {
        fprintf(stderr, "Usage: %s <absolute compatibility directory> [camera id]\n", argv[0]);
        return 2;
    }

    if (argc == 3) {
        char *end;
        id = strtoul(argv[2], &end, 10);
        if (argv[2][0] < '0' || argv[2][0] > '9' || *end != '\0' || id > UINT8_MAX) {
            fprintf(stderr, "Invalid camera id: %s\n", argv[2]);
            return 2;
        }
    }

    setvbuf(stdout, NULL, _IONBF, 0);
    alarm(30);
    hyb_set_root(argv[1]);
    puts("Loading the camera sensor interface");
    interface = hyb_dlopen(INTERFACE_PATH, RTLD_NOW);
    if (interface == NULL) {
        error = hyb_dlerror();
        fprintf(stderr, "Camera interface load failed: %s\n", error ? error : "unknown error");
        return 1;
    }
    get_num_of_cameras = (get_num_of_cameras_fn)hyb_dlsym(interface, "get_num_of_cameras");
    if (get_num_of_cameras == NULL) {
        error = hyb_dlerror();
        fprintf(stderr, "Camera count symbol lookup failed: %s\n", error ? error : "unknown error");
        return 1;
    }
    puts("Enumerating sensors (30-second alarm)");
    count = get_num_of_cameras();
    printf("Camera count: %u\n", count);
    result = count == 0;
    if (argc == 3) {
        if (id >= count) {
            fprintf(stderr, "Camera id %lu is outside the enumerated range\n", id);
            return 1;
        }
        result = probe_open_close(interface, (uint8_t)id);
    }
    alarm(0);
    return result;
}
