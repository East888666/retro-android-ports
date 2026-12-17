#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../../hyb/hyb.h"
#include "backend.h"

int main(int argc, char **argv)
{
    if (argc != 3 || strcmp(argv[2], JASON_CAMERA_PROTOCOL) ||
        (strcmp(argv[1], "0") && strcmp(argv[1], "1")))
        return 2;
    /* Only the camera worker changes directory or loads the vendor stack. */
    if (chdir("/") != 0)
        return 1;
    return jason_camera_stream(HYB_ROOT, argv[1][0] - '0', STDIN_FILENO);
}
