/* Check the actual PeripheralManager Binder registration, not just a PID. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <sys/types.h>
#include "binder.h"

int jason_ipc_storage_ready(void);
int jason_storage_paths_ready(void);

static void timed_out(int sig)
{
    (void)sig;
    _exit(124);
}

int main(int argc, char **argv)
{
    struct binder_state *bs;
    struct binder_io request, reply;
    unsigned char data[512];
    void *service;
    int result;
    if (argc != 2) {
        fprintf(stderr, "usage: jason-peripheral-check --manager|--storage|--paths\n");
        return 2;
    }
    signal(SIGALRM, timed_out);
    alarm(3);
    if (!strcmp(argv[1], "--storage")) return jason_ipc_storage_ready();
    if (!strcmp(argv[1], "--paths")) return jason_storage_paths_ready();
    if (strcmp(argv[1], "--manager")) return 2;
    bs = binder_open(128 * 1024);
    if (!bs) return 1;
    memset(&reply, 0, sizeof(reply));
    bio_init(&request, data, sizeof(data), 0);
    bio_put_uint32(&request, 0);
    bio_put_string16_x(&request, "android.os.IServiceManager");
    bio_put_string16_x(&request, "vendor.qcom.PeripheralManager");
    result = binder_call(bs, &request, &reply, BINDER_SERVICE_MANAGER,
                         SVC_MGR_CHECK_SERVICE);
    service = result ? NULL : bio_get_ref(&reply);
    result = service ? 0 : 1;
    binder_done(bs, &request, &reply);
    binder_close(bs);
    alarm(0);
    if (!result) puts("vendor.qcom.PeripheralManager registered on vndbinder");
    return result;
}
