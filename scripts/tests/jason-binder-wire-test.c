/* Exercise the actual C Binder transport with a capturing ioctl. No driver. */
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

#define ioctl jason_test_ioctl
#include JASON_BINDER_SOURCE
#undef ioctl

static unsigned seen;
static const void *expected_data;
static const void *expected_offsets;

int jason_test_ioctl(int fd, unsigned long request, ...)
{
    va_list args;
    struct binder_write_read *bwr;
    struct binder_txn txn;
    const unsigned char *wire;
    uint32_t cmd;
    assert(fd == 42 && request == BINDER_WRITE_READ);
    va_start(args, request);
    bwr = va_arg(args, struct binder_write_read *);
    va_end(args);
    assert(sizeof(txn) == 64);
    assert(bwr->write_size == sizeof(cmd) + sizeof(txn));
    wire = (const void *)(uintptr_t)bwr->write_buffer;
    memcpy(&cmd, wire, sizeof(cmd));
    memcpy(&txn, wire + sizeof(cmd), sizeof(txn));
    assert(cmd == BC_TRANSACTION);
    assert(txn.target == 7 && txn.code == SVC_MGR_CHECK_SERVICE);
    assert(txn.cookie == 0 && txn.flags == 0);
    assert(txn.sender_pid == 0 && txn.sender_euid == 0);
    assert(txn.data_size == 4 && txn.offs_size == 0);
    assert(txn.data == (uintptr_t)expected_data);
    assert(txn.offs == (uintptr_t)expected_offsets);
    ++seen;
    errno = EIO; /* Stop after capture: do not fabricate a Binder reply. */
    return -1;
}

int main(void)
{
    unsigned char data[64];
    struct binder_io request, reply;
    struct binder_state bs;
    memset(&bs, 0, sizeof(bs));
    bs.fd = 42;
    bio_init(&request, data, sizeof(data), 0);
    bio_put_uint32(&request, 0x12345678);
    expected_data = request.data0;
    expected_offsets = request.offs0;
    assert(binder_call(&bs, &request, &reply, (void *)7,
                       SVC_MGR_CHECK_SERVICE) == -1);
    assert(seen == 1);
    puts("PASS actual protocol-8 BC_TRANSACTION bytes: 4-byte command + 64-byte payload");
    return 0;
}
