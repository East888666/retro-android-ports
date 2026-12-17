/* Device-scoped transport for the stock KitKat C service manager/client.
 * binder.c and binder.h come from the matched protocol-8 platform patch.
 * Only the exact driver pathname changes; /dev/binder stays untouched.
 */
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>

static int jason_open_binder(const char *path, int flags)
{
    if (!strcmp(path, "/dev/binder"))
        path = "/dev/vndbinder";
    return open(path, flags);
}

#define open jason_open_binder
#include "binder.c"
#undef open
