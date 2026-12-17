/* SPDX-License-Identifier: Apache-2.0 */
/* ARM32 Pie imports missing from KitKat. Keep real I/O and failure
 * semantics; in particular, never turn FORTIFY failures into successful
 * no-ops. Socket buffer-size arguments precede flags in the Pie ABI.
 */
#ifndef JASON_HYB_COMPAT_IO_H
#define JASON_HYB_COMPAT_IO_H
#include <stdint.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

static ssize_t h_recvfrom_chk(int fd, void *buffer, size_t bytes,
                             size_t capacity, int flags,
                             struct sockaddr *address, socklen_t *length)
{
    if (bytes > capacity) abort();
    return recvfrom(fd, buffer, bytes, flags, address, length);
}

static ssize_t h_sendto_chk(int fd, const void *buffer, size_t bytes,
                           size_t capacity, int flags,
                           const struct sockaddr *address, socklen_t length)
{
    if (bytes > capacity) abort();
    return sendto(fd, buffer, bytes, flags, address, length);
}

static ssize_t h_pread_chk(int fd, void *buffer, size_t bytes,
                          off_t offset, size_t capacity)
{
    if (bytes > (SIZE_MAX >> 1) || bytes > capacity) abort();
    return pread(fd, buffer, bytes, offset);
}

static int h_fallocate64(int fd, int mode, int64_t offset, int64_t length)
{
    /* ARM EABI: fd/mode already occupy r0/r1; the two signed 64-bit
     * values occupy aligned r2/r3 and r4/r5. Preserve their high words.
     * syscall() supplies normal errno/-1 semantics, including failures.
     */
    return (int)syscall(__NR_fallocate, fd, mode,
                        (uint32_t)offset, (uint32_t)((uint64_t)offset >> 32),
                        (uint32_t)length, (uint32_t)((uint64_t)length >> 32));
}
#endif
