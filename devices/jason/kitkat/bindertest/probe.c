/* SPDX-License-Identifier: Apache-2.0 */
/* Bounded, explicit Binder bringup. Never replaces /system files or init. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <linux/sched.h>
#include "../graphics_config.h"

/* These two fixed-width ioctls are identical in protocols 7 and 8. Do not
 * include the checkout's possibly still protocol-7 linux/binder.h here. */
struct probe_version { int32_t protocol_version; };
#define PROBE_VERSION _IOWR('b', 9, struct probe_version)
#define PROBE_THREADS _IOW('b', 5, uint32_t)

static volatile sig_atomic_t interrupted;
static pid_t manager = -1, server = -1, client = -1, animation = -1;

static void stop_requested(int sig) { interrupted = sig; }

static int64_t now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return -1;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int probe(void)
{
    struct probe_version v = { -1 };
    uint32_t threads = 1;
    void *mapping;
    int fd = open("/dev/binder", O_RDWR | O_CLOEXEC);
    if (fd < 0) { perror("FAIL open /dev/binder"); return -1; }
    if (ioctl(fd, PROBE_VERSION, &v)) {
        perror("FAIL BINDER_VERSION"); close(fd); return -1;
    }
    printf("PROBE pid=%ld uid=%ld pointer_bits=%u kernel_protocol=%ld version_ioctl=0x%08lx\n",
           (long)getpid(), (long)getuid(), (unsigned)(sizeof(void *) * 8),
           (long)v.protocol_version, (unsigned long)PROBE_VERSION);
    if (ioctl(fd, PROBE_THREADS, &threads)) {
        perror("FAIL BINDER_SET_MAX_THREADS"); close(fd); return -1;
    }
    mapping = mmap(NULL, 128 * 1024, PROT_READ, MAP_PRIVATE, fd, 0);
    if (mapping == MAP_FAILED) {
        perror("FAIL binder mmap"); close(fd); return -1;
    }
    munmap(mapping, 128 * 1024);
    close(fd);
    printf("PASS probe: version + max_threads + mmap; no context manager claimed\n");
    return v.protocol_version;
}

/* This stage-1-only test must not steal or use an existing binder context.
 * Refuse *any* observed /dev/binder holder, including manually started ones.
 * This is a preflight, not an atomic lock against a concurrently starting app. */
static int require_idle_devices(int graphics)
{
    struct stat binder_node, fb_node, gpu_node, st;
    struct dirent *process, *entry;
    DIR *proc;
    int busy = 0;
    if (geteuid() != 0) { fprintf(stderr, "FAIL --run needs root stage-1 ADB\n"); return -1; }
    if (stat("/dev/binder", &binder_node) || !S_ISCHR(binder_node.st_mode)) return -1;
    if (graphics && (stat("/dev/graphics/fb0", &fb_node) || stat("/dev/kgsl-3d0", &gpu_node))) return -1;
    proc = opendir("/proc");
    if (!proc) { perror("FAIL scan /proc"); return -1; }
    while ((process = readdir(proc))) {
        char path[PATH_MAX];
        DIR *fds;
        long pid;
        char *end;
        if (process->d_name[0] < '0' || process->d_name[0] > '9') continue;
        pid = strtol(process->d_name, &end, 10);
        if (*end || pid == (long)getpid()) continue;
        if (snprintf(path, sizeof(path), "/proc/%ld/fd", pid) >= (int)sizeof(path)) { busy = 1; break; }
        fds = opendir(path);
        if (!fds) {
            if (errno == ENOENT || errno == ESRCH) continue;
            fprintf(stderr, "FAIL cannot inspect %s: %s\n", path, strerror(errno));
            busy = 1; break;
        }
        while ((entry = readdir(fds))) {
            if (entry->d_name[0] == '.') continue;
            if (snprintf(path, sizeof(path), "/proc/%ld/fd/%s", pid, entry->d_name) >= (int)sizeof(path)) { busy = 1; break; }
            if (stat(path, &st)) {
                if (errno == ENOENT || errno == ESRCH) continue;
                fprintf(stderr, "FAIL cannot inspect %s: %s\n", path, strerror(errno));
                busy = 1; break;
            }
            if (S_ISCHR(st.st_mode) && (st.st_rdev == binder_node.st_rdev ||
                    (graphics && (st.st_rdev == fb_node.st_rdev || st.st_rdev == gpu_node.st_rdev)))) {
                fprintf(stderr, "REFUSE existing Binder/display/GPU user pid=%ld fd=%s; stop it explicitly or reboot the stage-1 image\n", pid, entry->d_name);
                busy = 1;
            }
        }
        closedir(fds);
        if (busy) break;
    }
    closedir(proc);
    return busy ? -1 : 0;
}

static void terminate_owned(pid_t *pid)
{
    int status, i;
    pid_t result;
    if (*pid <= 0) return;
    kill(*pid, SIGTERM);
    for (i = 0; i < 5; ++i) {
        result = waitpid(*pid, &status, WNOHANG);
        if (result == *pid || (result < 0 && errno == ECHILD)) { *pid = -1; return; }
        usleep(50000);
    }
    kill(*pid, SIGKILL);
    do { result = waitpid(*pid, &status, 0); } while (result < 0 && errno == EINTR);
    *pid = -1;
}

static int alive(pid_t *pid, const char *label)
{
    int status;
    pid_t r;
    if (*pid <= 0) return 0;
    r = waitpid(*pid, &status, WNOHANG);
    if (r == 0 || (r < 0 && errno == EINTR)) return 1;
    fprintf(stderr, "FAIL %s exited before expected completion", label);
    if (r > 0) fprintf(stderr, " (wait status=0x%x)", status);
    fprintf(stderr, "\n");
    *pid = -1;
    return 0;
}

static pid_t launch(const char *path, char *const args[], const char *libs)
{
    pid_t p = fork();
    if (p == 0) {
        if (setenv("LD_LIBRARY_PATH", libs, 1)) _exit(126);
        execv(path, args);
        perror("FAIL exec candidate");
        _exit(127);
    }
    if (p < 0) perror("FAIL fork");
    return p;
}

static int wait_client(unsigned timeout_ms, int need_server)
{
    int status;
    int64_t deadline = now_ms() + timeout_ms;
    while (!interrupted && now_ms() < deadline) {
        pid_t r = waitpid(client, &status, WNOHANG);
        if (r == client) {
            client = -1;
            if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return 0;
            fprintf(stderr, "FAIL client wait status=0x%x\n", status);
            return -1;
        }
        if (r < 0 && errno != EINTR) { client = -1; perror("FAIL waitpid"); return -1; }
        if (!alive(&manager, "candidate servicemanager") || (need_server && !alive(&server, "test server"))) return -1;
        usleep(100000);
    }
    fprintf(stderr, "FAIL client timeout or interrupted (%d)\n", (int)interrupted);
    return -1;
}

/* The absolute EGL loader path is fixed in KitKat. Test a candidate in a
 * private, non-propagating mount namespace, never replacing the system file.
 * All children are reaped before this process exits and drops the namespace. */
static int candidate_egl(const char *root)
{
    char source[PATH_MAX], before[128], after[128];
    const char *target = "/system/lib/egl/libEGL_adreno.so";
    struct stat original, candidate, bound, init_ns, self_ns;
    ssize_t n;
    snprintf(source, sizeof(source), "%s/libEGL_adreno.so", root);
    if (stat(source, &candidate) || !S_ISREG(candidate.st_mode) || stat(target, &original)) {
        perror("FAIL candidate EGL files"); return -1;
    }
    n = readlink("/proc/self/ns/mnt", before, sizeof(before)-1);
    if (n < 0) return -1;
    before[n] = 0;
    if (syscall(__NR_unshare, CLONE_NEWNS) || mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)) {
        perror("FAIL private mount namespace; refusing global bind"); return -1;
    }
    if (stat("/proc/1/ns/mnt", &init_ns) || stat("/proc/self/ns/mnt", &self_ns) ||
            init_ns.st_ino == self_ns.st_ino) {
        fprintf(stderr,"FAIL namespace not isolated from init\n"); return -1;
    }
    if (mount(source, target, NULL, MS_BIND, NULL) ||
            mount(NULL, target, NULL, MS_BIND | MS_REMOUNT | MS_RDONLY, NULL) ||
            stat(target, &bound) || bound.st_dev != candidate.st_dev || bound.st_ino != candidate.st_ino) {
        perror("FAIL private EGL bind/readback"); return -1;
    }
    n = readlink("/proc/self/ns/mnt", after, sizeof(after)-1);
    if (n < 0) return -1;
    after[n] = 0;
    printf("NAMESPACE %s -> %s init_ino=%llu candidate=%s target=%s bound_inode=%llu readonly (private; /system file unchanged)\n",
            before,after,(unsigned long long)init_ns.st_ino,source,target,(unsigned long long)bound.st_ino);
    return 0;
}

static int run(const char *directory, int graphics)
{
    char root[PATH_MAX], sm[PATH_MAX], test[PATH_MAX], libs[PATH_MAX], name[100], fdarg[24];
    struct sigaction sa;
    struct pollfd pollfd;
    int ready[2], ok = 0;
    int64_t deadline;
    char byte = 0;
    if (probe() != 8) {
        fprintf(stderr, "REFUSE candidate runtime requires protocol 8; preserve this output\n"); return 1;
    }
    if (require_idle_devices(0)) return 1;
    if (!realpath(directory, root)) { perror("FAIL bundle directory"); return 1; }
    if (strlen(root) > PATH_MAX - 64) return 1;
    snprintf(sm, sizeof(sm), "%s/servicemanager", root);
    snprintf(test, sizeof(test), "%s/%s", root, graphics ? "jason-bqtest" : "jason-bindertest");
    snprintf(libs, sizeof(libs), "%s/lib", root);
    snprintf(name, sizeof(name), "retro.jason.%s.test.%ld", graphics ? "bq" : "binder", (long)getpid());
    if (access(sm, X_OK) || access(test, X_OK)) { perror("FAIL bundle executable"); return 1; }
    if (graphics == 2 && candidate_egl(root)) return 1;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = stop_requested;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL); sigaction(SIGTERM, &sa, NULL); sigaction(SIGHUP, &sa, NULL);
    sigaction(SIGPIPE, &sa, NULL);
    printf("RUN service=%s candidate_libs=%s (no init or /system edits)\n", name, libs);
    {
        char *args[] = {sm, NULL};
        manager = launch(sm, args, libs);
    }
    if (manager < 0) goto cleanup;
    if (pipe(ready)) { perror("FAIL readiness pipe"); goto cleanup; }
    fcntl(ready[0], F_SETFD, FD_CLOEXEC);
    snprintf(fdarg, sizeof(fdarg), "%d", ready[1]);
    {
        char *args[] = {test, "--server", name, fdarg, NULL};
        server = launch(test, args, libs);
    }
    close(ready[1]);
    if (server < 0) { close(ready[0]); goto cleanup; }
    pollfd.fd = ready[0]; pollfd.events = POLLIN; pollfd.revents = 0;
    deadline = now_ms() + 8000;
    while (!interrupted && now_ms() < deadline) {
        if (!alive(&manager, "candidate servicemanager") || !alive(&server, "test server")) break;
        if (poll(&pollfd, 1, 100) > 0) {
            if ((pollfd.revents & POLLIN) && read(ready[0], &byte, 1) != 1) byte = 0;
            break;
        }
    }
    close(ready[0]);
    if (byte != 'R') { fprintf(stderr, "FAIL server registration/readiness (8 second limit)\n"); goto cleanup; }
    {
        char *args[] = {test, "--client", name, NULL};
        client = launch(test, args, libs);
    }
    if (client < 0 || wait_client(graphics ? 25000 : 12000, 1)) goto cleanup;
    if (!alive(&manager, "candidate servicemanager") || !alive(&server, "test server")) goto cleanup;
    terminate_owned(&server);
    {
        char *args[] = {test, "--absent", name, NULL};
        client = launch(test, args, libs);
    }
    if (client < 0 || wait_client(7000, 0) || !alive(&manager, "candidate servicemanager")) goto cleanup;
    ok = 1;
cleanup:
    terminate_owned(&client); terminate_owned(&server); terminate_owned(&manager);
    if (graphics)
        printf("%s BufferQueue integration: %s; owned children stopped\n", ok ? "PASS" : "FAIL",
               ok ? "isolated producer/consumer completed, service death checked" : "test did not complete");
    else
        printf("%s Binder integration: protocol=8 registration/lookup, 16 RPCs, callbacks, bidirectional FDs, service death cleanup; owned children stopped\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

static int save_sf_maps(const char *root)
{
    char path[PATH_MAX], line[PATH_MAX+256], expected[PATH_MAX];
    const char *names[] = {"libbinder.so", "libgui.so", "libui.so", "libsurfaceflinger.so", "libEGL_adreno.so"};
    int found[5] = {0,0,0,0,0}, bad = 0;
    unsigned i;
    FILE *source, *saved;
    snprintf(path, sizeof(path), "/proc/%ld/maps", (long)server);
    source = fopen(path, "r");
    snprintf(path, sizeof(path), "%s/server.maps", root);
    saved = fopen(path, "w");
    if (!source || !saved) {
        if (source) fclose(source);
        if (saved) fclose(saved);
        return -1;
    }
    while (fgets(line, sizeof(line), source)) {
        fputs(line, saved);
        for (i=0;i<5;i++) {
            char suffix[64], *mapped;
            snprintf(suffix, sizeof(suffix), "/%s", names[i]);
            if (!strstr(line, suffix)) continue;
            mapped = strchr(line, '/');
            if (!mapped) { bad=1; continue; }
            /* libhyb also maps the real vendor EGL with the same basename.
             * Verify the platform shim at its fixed loader path, whose
             * dev/inode was checked by candidate_egl() in this namespace. */
            if (i==4 && !strncmp(mapped, HYB_VENDOR_LIB_DIR "/", sizeof(HYB_VENDOR_LIB_DIR))) continue;
            if (i==4) snprintf(expected,sizeof(expected),"/system/lib/egl/libEGL_adreno.so");
            else snprintf(expected, sizeof(expected), "%s/lib/%s", root, names[i]);
            /* Do not mutate the line: other tests still inspect it. */
            if (strncmp(mapped, expected, strlen(expected)) ||
                    (mapped[strlen(expected)]!='\n' && mapped[strlen(expected)]!='\r' && mapped[strlen(expected)]!=0)) bad=1;
            else found[i]=1;
        }
    }
    if (ferror(source)) bad=1;
    fclose(source); if (fclose(saved)) bad=1;
    printf("MAPS SurfaceFlinger candidate binder/gui/ui/sf/egl=%d/%d/%d/%d/%d wrong=%d\n",found[0],found[1],found[2],found[3],found[4],bad);
    return !bad && found[0] && found[1] && found[2] && found[3] && found[4] ? 0 : -1;
}

static int run_sf(const char *directory, int bootanim)
{
    char root[PATH_MAX], sm[PATH_MAX], sf[PATH_MAX], test[PATH_MAX], libs[PATH_MAX], anim[PATH_MAX];
    struct sigaction sa;
    int ok = 0;
    if (probe() != 8 || require_idle_devices(1)) return 1;
    if (!realpath(directory, root) || strlen(root) > PATH_MAX - 64) return 1;
    snprintf(sm, sizeof(sm), "%s/servicemanager", root);
    snprintf(sf, sizeof(sf), "%s/surfaceflinger", root);
    snprintf(test, sizeof(test), "%s/jason-sftest", root);
    snprintf(libs, sizeof(libs), "%s/lib", root);
    snprintf(anim, sizeof(anim), "%s/bootanimation", root);
    if (bootanim && access(anim, X_OK)) return 1;
    if (access(sm, X_OK) || access(sf, X_OK) || access(test, X_OK) || candidate_egl(root)) return 1;
    memset(&sa, 0, sizeof(sa)); sa.sa_handler = stop_requested;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL); sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL); sigaction(SIGPIPE, &sa, NULL);
    printf("RUN isolated SurfaceFlinger candidate_libs=%s\n", libs);
    { char *args[] = {sm, NULL}; manager = launch(sm, args, libs); }
    if (manager < 0) goto cleanup;
    { char *args[] = {sf, NULL}; server = launch(sf, args, libs); }
    if (server < 0) goto cleanup;
    printf("OWNED manager=%ld surfaceflinger=%ld supervisor=%ld\n", (long)manager, (long)server, (long)getpid());
    if (bootanim) {
        char *args[] = {test, "--wait-sf", root, NULL}; client = launch(test, args, libs);
        if (client < 0 || wait_client(15000, 1)) goto cleanup;
        { char *a[] = {anim, NULL}; animation = launch(anim, a, libs); }
        if (animation < 0) goto cleanup;
        printf("OWNED bootanimation=%ld\n", (long)animation);
    }
    { char *args[] = {test, bootanim ? "--boot-watch" : "--layers", root, NULL}; client = launch(test, args, libs); }
    if (bootanim && client>0) {
        char path[PATH_MAX], line[PATH_MAX+256]; FILE *src, *dst;
        int i;
        for(i=0;i<20&&!interrupted;i++) {
            if(!alive(&animation,"bootanimation")||!alive(&server,"SurfaceFlinger")||!alive(&manager,"servicemanager"))goto cleanup;
            usleep(100000);
        }
        snprintf(path,sizeof(path),"/proc/%ld/maps",(long)animation);src=fopen(path,"r");
        snprintf(path,sizeof(path),"%s/bootanimation.maps",root);dst=fopen(path,"w");
        if(!src||!dst){if(src)fclose(src);if(dst)fclose(dst);goto cleanup;}
        while(fgets(line,sizeof(line),src))fputs(line,dst);
        i=ferror(src);fclose(src);if(fclose(dst))i=1;if(i)goto cleanup;
    }
    if (client < 0 || wait_client(80000, 1)) goto cleanup;
    if (!alive(&manager, "candidate servicemanager") || !alive(&server, "SurfaceFlinger")) goto cleanup;
    if (save_sf_maps(root)) { fprintf(stderr, "FAIL SurfaceFlinger candidate maps\n"); goto cleanup; }
    if (bootanim) {
        int status, exited = 0;
        int64_t deadline = now_ms()+8000;
        /* --boot-watch requested service.bootanim.exit=1 after sampling. */
        while (!interrupted && now_ms()<deadline) {
            pid_t r=waitpid(animation,&status,WNOHANG);
            if (r==animation) { animation=-1; exited=WIFEXITED(status)&&WEXITSTATUS(status)==0; break; }
            if (r<0 && errno!=EINTR) break;
            usleep(100000);
        }
        if (!exited) { fprintf(stderr,"FAIL bootanimation graceful exit\n"); goto cleanup; }
        printf("PASS bootanimation exited normally after exit property\n");
        { char *args[] = {test,"--boot-gone",root,NULL}; client=launch(test,args,libs); }
        if (client<0 || wait_client(7000,1)) goto cleanup;
    }
    terminate_owned(&server);
    { char *args[] = {test, "--absent", "SurfaceFlinger", NULL}; client = launch(test, args, libs); }
    if (client < 0 || wait_client(7000, 0) || !alive(&manager, "candidate servicemanager")) goto cleanup;
    ok = 1;
cleanup:
    terminate_owned(&client); terminate_owned(&animation); terminate_owned(&server); terminate_owned(&manager);
    printf("%s %s integration: owned children stopped\n", ok ? "PASS" : "FAIL",bootanim?"BootAnimation":"SurfaceFlinger");
    return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    if (argc == 2 && !strcmp(argv[1], "--probe")) return probe() < 0 ? 1 : 0;
    if (argc == 3 && !strcmp(argv[1], "--run")) return run(argv[2], 0);
    if (argc == 3 && !strcmp(argv[1], "--run-bq")) return run(argv[2], 1);
    if (argc == 3 && !strcmp(argv[1], "--run-bq-shim")) return run(argv[2], 2);
    if (argc == 3 && !strcmp(argv[1], "--run-sf-shim")) return run_sf(argv[2],0);
    if (argc == 3 && !strcmp(argv[1], "--run-bootanim-shim")) return run_sf(argv[2],1);
    printf("Usage: %s --probe | --run ABSOLUTE_BUNDLE_DIRECTORY | --run-bq DIRECTORY | --run-bq-shim DIRECTORY | --run-sf-shim DIRECTORY | --run-bootanim-shim DIRECTORY\n", argv[0]);
    printf("Use only on the idle root-ADB support image. --run requires protocol 8.\n");
    return (argc == 2 && !strcmp(argv[1], "--help")) ? 0 : 2;
}
