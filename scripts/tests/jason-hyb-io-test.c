/* Execute actual compatibility I/O; mock only ARM's fallocate register ABI. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

static long arm_syscall(long number, ...);
#define syscall arm_syscall
#include "compat_io.h"
#undef syscall

static int fallocate_error;
static long arm_syscall(long number, ...)
{
    va_list args;
    assert(number == __NR_fallocate);
    va_start(args, number);
    assert(va_arg(args, int) == 12);
    assert(va_arg(args, int) == 3);
    assert(va_arg(args, unsigned int) == 0x55667788);
    assert(va_arg(args, unsigned int) == 0x11223344);
    assert(va_arg(args, unsigned int) == 0xddeeff00);
    assert(va_arg(args, unsigned int) == 0x99aabbcc);
    va_end(args);
    if (fallocate_error) { errno = EOPNOTSUPP; return -1; }
    return 0;
}

static void overflow(int mode)
{
    int status;
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        struct rlimit no_core = {0, 0};
        char bytes[4] = {0};
        setrlimit(RLIMIT_CORE, &no_core);
        if (mode == 0) h_recvfrom_chk(-1, bytes, 5, sizeof(bytes), 0, NULL, NULL);
        if (mode == 1) h_sendto_chk(-1, bytes, 5, sizeof(bytes), 0, NULL, 0);
        if (mode == 2) h_pread_chk(-1, bytes, 5, 0, sizeof(bytes));
        if (mode == 3) h_pread_chk(-1, bytes, SIZE_MAX, 0, SIZE_MAX);
        _exit(70);
    }
    assert(waitpid(child, &status, 0) == child);
    assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}

int main(void)
{
    int fd[2], i;
    char buffer[8] = {0};
    const char payload[] = "abcd";
    FILE *file = tmpfile();
    assert(file);
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, fd) == 0);
    assert(h_sendto_chk(fd[0], payload, 4, 4, 0, NULL, 0) == 4);
    assert(h_recvfrom_chk(fd[1], buffer, 4, 4, MSG_PEEK, NULL, NULL) == 4);
    assert(!memcmp(buffer, payload, 4));
    memset(buffer, 0, sizeof(buffer));
    assert(h_recvfrom_chk(fd[1], buffer, 2, 2, MSG_TRUNC, NULL, NULL) == 4);
    assert(!memcmp(buffer, payload, 2) && !buffer[2]);
    assert(h_recvfrom_chk(fd[1], buffer, 4, 4, MSG_DONTWAIT, NULL, NULL) == -1);
    assert(errno == EAGAIN || errno == EWOULDBLOCK);
    assert(h_sendto_chk(-1, payload, 4, 4, 0, NULL, 0) == -1 && errno == EBADF);
    assert(h_recvfrom_chk(-1, buffer, 4, 4, 0, NULL, NULL) == -1 && errno == EBADF);
    assert(fwrite("01234567", 1, 8, file) == 8 && !fflush(file));
    assert(fseek(file, 1, SEEK_SET) == 0);
    assert(h_pread_chk(fileno(file), buffer, 4, 3, sizeof(buffer)) == 4);
    assert(!memcmp(buffer, "3456", 4) && ftell(file) == 1);
    assert(h_pread_chk(-1, buffer, 1, 0, sizeof(buffer)) == -1 && errno == EBADF);
    assert(h_fallocate64(12, 3, INT64_C(0x1122334455667788),
                          (int64_t)UINT64_C(0x99aabbccddeeff00)) == 0);
    fallocate_error = 1;
    assert(h_fallocate64(12, 3, INT64_C(0x1122334455667788),
                          (int64_t)UINT64_C(0x99aabbccddeeff00)) == -1 && errno == EOPNOTSUPP);
    for (i = 0; i < 4; ++i) overflow(i);
    close(fd[0]); close(fd[1]); fclose(file);
    puts("PASS actual FORTIFY I/O: datagrams/peek/truncation/errors, pread offset, overflow aborts and ARM32 fallocate64 high words/errno");
    return 0;
}
