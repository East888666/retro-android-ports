/* Run the matched KitKat C registry on the separate vendor Binder context.
 * Its pre-HIDL IServiceManager transactions are used by the audited Pie
 * libperipheral_client. vnd_binder.c redirects only the driver open.
 * Never start the Pie framework service manager on the KitKat context.
 */
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <sys/types.h>
#include "binder.h"

static int jason_become_context_manager(struct binder_state *bs)
{
    if (!bs) { errno = ENODEV; return -1; }
    return binder_become_context_manager(bs);
}

#define binder_become_context_manager jason_become_context_manager
#include "service_manager.c"
#undef binder_become_context_manager
