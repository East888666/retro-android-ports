/* KitKat cannot retain Pie init capabilities or an extracted ELF's file
 * capabilities. Mirror CNSS NET_ADMIN or PM's stock NET_BIND_SERVICE xattr
 * with a compile-time profile, failing closed if
 * the retained kernel cannot preserve the ambient cap across exec.
 * This binary is not setuid; only the root init service may invoke it.
 */
#include <errno.h>
#include <grp.h>
#include <linux/capability.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <android/log.h>
#include <private/android_filesystem_config.h>

#ifndef PR_CAP_AMBIENT
#define PR_CAP_AMBIENT 47
#define PR_CAP_AMBIENT_RAISE 2
#define PR_CAP_AMBIENT_CLEAR_ALL 4
#endif

#ifdef JASON_PM_SERVICE
#define JASON_DAEMON "pm-service"
#define JASON_LOG_TAG "jason-pm-launch"
#define JASON_CAPABILITY CAP_NET_BIND_SERVICE
#else
#define JASON_DAEMON "cnss-daemon"
#define JASON_LOG_TAG "jason-cnss-launch"
#define JASON_CAPABILITY CAP_NET_ADMIN
#endif

static int failure(const char *step)
{
    __android_log_print(ANDROID_LOG_ERROR, JASON_LOG_TAG, "%s: %s", step, strerror(errno));
    return 1;
}

int main(void)
{
    struct __user_cap_header_struct header;
    struct __user_cap_data_struct caps[2];
#ifdef JASON_PM_SERVICE
    const gid_t groups[] = {AID_SYSTEM};
    char *const args[] = {JASON_DAEMON, NULL};
#else
    const gid_t groups[] = {AID_SYSTEM, AID_INET, AID_NET_ADMIN, AID_WIFI};
    char *const args[] = {JASON_DAEMON, "-n", "-l", NULL};
#endif
    if (getuid() != 0) { errno = EPERM; return failure("requires init root"); }
    memset(&header, 0, sizeof(header));
    memset(caps, 0, sizeof(caps));
    header.version = _LINUX_CAPABILITY_VERSION_3;
    caps[JASON_CAPABILITY / 32].permitted = 1U << (JASON_CAPABILITY % 32);
    caps[JASON_CAPABILITY / 32].effective = caps[JASON_CAPABILITY / 32].permitted;
    caps[JASON_CAPABILITY / 32].inheritable = caps[JASON_CAPABILITY / 32].permitted;
    if (prctl(PR_SET_KEEPCAPS, 1, 0, 0, 0)) return failure("keepcaps");
    if (setgroups(sizeof(groups) / sizeof(groups[0]), groups)
            || setgid(AID_SYSTEM) || setuid(AID_SYSTEM)) return failure("drop uid/groups");
    if (syscall(__NR_capset, &header, caps)) return failure("capset");
    if (prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0)
            || prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_RAISE, JASON_CAPABILITY, 0, 0))
        return failure("ambient capability unavailable");
    if (prctl(PR_SET_KEEPCAPS, 0, 0, 0, 0)) return failure("clear keepcaps");
    unsetenv("LD_PRELOAD"); unsetenv("LD_CONFIG_FILE"); unsetenv("LD_AUDIT");
    if (setenv("LD_LIBRARY_PATH", "/system/jason-peripherals/lib64", 1)) return failure("private library path");
    execv("/system/bin/jason-peripherals/" JASON_DAEMON, args);
    return failure("exec " JASON_DAEMON);
}
