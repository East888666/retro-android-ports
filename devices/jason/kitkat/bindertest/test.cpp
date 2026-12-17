/* SPDX-License-Identifier: Apache-2.0 */
/* Tests the actual platform libbinder, not a private raw-ioctl substitute. */
#include <binder/Binder.h>
#include <binder/IPCThreadState.h>
#include <binder/IServiceManager.h>
#include <binder/Parcel.h>
#include <binder/ProcessState.h>
#include <utils/String16.h>
#include <linux/binder.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if BINDER_CURRENT_PROTOCOL_VERSION != 8
#error Apply the paired KitKat protocol-8 Binder patches before building this candidate
#endif
typedef char check_write_read[(sizeof(binder_write_read) == 48) ? 1 : -1];
typedef char check_transaction[(sizeof(binder_transaction_data) == 64) ? 1 : -1];
typedef char check_flat[(sizeof(flat_binder_object) == 24) ? 1 : -1];
typedef char check_offset[(sizeof(binder_size_t) == 8) ? 1 : -1];
typedef char check_arm32[(sizeof(void *) == 4) ? 1 : -1];

using namespace android;
static const String16 token("retro.jason.IBinderProbe");
static const String16 label("jason-binder-\xe6\xb5\x8b\xe8\xaf\x95");
static const uint32_t ECHO = IBinder::FIRST_CALL_TRANSACTION;
static const uint32_t CALLBACK = ECHO + 1;
static const int32_t mask = 0x13572468;
static const int64_t wideBase = 0x1234567800000000LL;
static const int64_t wideMask = 0x0011223344556677LL;

class Fd {
public:
    explicit Fd(int value) : fd(value) {}
    ~Fd() { if (fd >= 0) close(fd); }
    void release() { fd = -1; }
private:
    int fd;
    Fd(const Fd&);
    Fd& operator=(const Fd&);
};

static bool transfer(int fd, void *buffer, size_t size, bool writing)
{
    char *p = static_cast<char *>(buffer);
    while (size) {
        ssize_t n = writing ? write(fd, p, size) : read(fd, p, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n; size -= n;
    }
    return true;
}

static bool candidate_mapping()
{
    char exe[PATH_MAX], expected[PATH_MAX], line[PATH_MAX + 256];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0 || n >= static_cast<ssize_t>(sizeof(exe) - 1)) return false;
    exe[n] = 0;
    char *slash = strrchr(exe, '/');
    if (!slash) return false;
    *slash = 0;
    if (strlen(exe) > PATH_MAX - 32) return false;
    snprintf(expected, sizeof(expected), "%s/lib/libbinder.so", exe);
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps) return false;
    bool found = false, wrong = false;
    while (fgets(line, sizeof(line), maps)) {
        if (!strstr(line, "libbinder.so")) continue;
        char *path = strchr(line, '/');
        if (!path) { wrong = true; continue; }
        path[strcspn(path, "\r\n")] = 0;
        if (strcmp(path, expected)) { fprintf(stderr, "FAIL unexpected Binder mapping: %s\n", path); wrong = true; }
        else found = true;
    }
    fclose(maps);
    if (!found || wrong) return false;
    printf("MAPS pid=%ld candidate=%s protocol=%d bwr=%u txn=%u flat=%u offset=%u\n",
           static_cast<long>(getpid()), expected, BINDER_CURRENT_PROTOCOL_VERSION,
           static_cast<unsigned>(sizeof(binder_write_read)),
           static_cast<unsigned>(sizeof(binder_transaction_data)),
           static_cast<unsigned>(sizeof(::flat_binder_object)),
           static_cast<unsigned>(sizeof(binder_size_t)));
    return true;
}

class Callback : public BBinder {
public:
    Callback() : count(0), lastSequence(0), sender(0) {}
    unsigned count;
    int32_t lastSequence;
    pid_t sender;
protected:
    virtual status_t onTransact(uint32_t code, const Parcel& data, Parcel *reply, uint32_t flags)
    {
        if (code != CALLBACK) return BBinder::onTransact(code, data, reply, flags);
        if (!data.enforceInterface(token)) return PERMISSION_DENIED;
        const int32_t sequence = data.readInt32();
        if (data.errorCheck() || data.dataAvail() || sequence <= 0) return BAD_VALUE;
        sender = IPCThreadState::self()->getCallingPid();
        lastSequence = sequence;
        ++count;
        return reply->writeInt32(sequence ^ mask);
    }
};

class Echo : public BBinder {
protected:
    virtual status_t onTransact(uint32_t code, const Parcel& data, Parcel *reply, uint32_t flags)
    {
        if (code != ECHO) return BBinder::onTransact(code, data, reply, flags);
        if (!data.enforceInterface(token)) return PERMISSION_DENIED;
        const pid_t caller = IPCThreadState::self()->getCallingPid();
        const uid_t uid = IPCThreadState::self()->getCallingUid();
        const int32_t sequence = data.readInt32();
        const int64_t wide = data.readInt64();
        const String16 text = data.readString16();
        const sp<IBinder> callback = data.readStrongBinder();
        const int fd = data.readFileDescriptor();
        if (data.errorCheck() || data.dataAvail() || sequence <= 0 || sequence > 16 ||
            wide != wideBase + sequence || text != label ||
            callback == NULL || callback->remoteBinder() == NULL || fd < 0 || caller == getpid()) return BAD_VALUE;
        int32_t payload = 0;
        if (!transfer(fd, &payload, sizeof(payload), false) || payload != sequence * 7) return BAD_VALUE;
        Parcel call, answer;
        if (call.writeInterfaceToken(token) || call.writeInt32(sequence)) return NO_MEMORY;
        const status_t status = callback->transact(CALLBACK, call, &answer);
        if (status || answer.readInt32() != (sequence ^ mask) || answer.errorCheck() || answer.dataAvail()) return BAD_VALUE;
        int pipes[2];
        if (pipe(pipes)) return -errno;
        Fd readEnd(pipes[0]), writeEnd(pipes[1]);
        payload += 1;
        if (!transfer(pipes[1], &payload, sizeof(payload), true)) return BAD_VALUE;
        if (reply->writeInt32(sequence) || reply->writeInt64(wide ^ wideMask) ||
            reply->writeString16(text) || reply->writeInt32(getpid()) || reply->writeInt32(caller) ||
            reply->writeInt32(uid) || reply->writeStrongBinder(callback)) return NO_MEMORY;
        const status_t result = reply->writeFileDescriptor(pipes[0], true);
        if (!result) readEnd.release();
        printf("SERVER seq=%ld caller=%ld uid=%ld callback+fd=OK\n", static_cast<long>(sequence), static_cast<long>(caller), static_cast<long>(uid));
        return result;
    }
};

static int run_server(const char *name, int ready)
{
    alarm(25);
    const sp<IServiceManager> sm = defaultServiceManager();
    const sp<IBinder> service = new Echo;
    const status_t status = sm->addService(String16(name), service);
    if (status) { fprintf(stderr, "FAIL addService status=%ld\n", static_cast<long>(status)); return 1; }
    printf("SERVER registered %s pid=%ld\n", name, static_cast<long>(getpid()));
    char byte = 'R';
    const bool sent = transfer(ready, &byte, 1, true);
    close(ready);
    if (!sent) return 1;
    IPCThreadState::self()->joinThreadPool();
    return 1;
}

static int run_client(const char *name)
{
    alarm(10);
    const sp<IServiceManager> sm = defaultServiceManager();
    const sp<IBinder> service = sm->checkService(String16(name));
    if (service == NULL || service->remoteBinder() == NULL || service->pingBinder()) {
        fprintf(stderr, "FAIL remote lookup/ping\n"); return 1;
    }
    const sp<Callback> callback = new Callback;
    pid_t serverPid = 0;
    for (int32_t seq = 1; seq <= 16; ++seq) {
        int pipes[2];
        if (pipe(pipes)) { perror("FAIL pipe"); return 1; }
        Fd readEnd(pipes[0]), writeEnd(pipes[1]);
        int32_t payload = seq * 7;
        if (!transfer(pipes[1], &payload, sizeof(payload), true)) return 1;
        Parcel data, reply;
        const int64_t wide = wideBase + seq;
        if (data.writeInterfaceToken(token) || data.writeInt32(seq) || data.writeInt64(wide) ||
            data.writeString16(label) || data.writeStrongBinder(callback) || data.writeFileDescriptor(pipes[0])) return 1;
        const status_t status = service->transact(ECHO, data, &reply);
        if (status) { fprintf(stderr, "FAIL transact seq=%ld status=%ld\n", static_cast<long>(seq), static_cast<long>(status)); return 1; }
        const int32_t got = reply.readInt32();
        const int64_t gotWide = reply.readInt64();
        const String16 text = reply.readString16();
        const pid_t remote = reply.readInt32();
        const pid_t caller = reply.readInt32();
        const uid_t uid = reply.readInt32();
        const sp<IBinder> returned = reply.readStrongBinder();
        const int fd = reply.readFileDescriptor();
        int32_t response = 0;
        if (seq == 1) serverPid = remote;
        if (reply.errorCheck() || reply.dataAvail() || got != seq || gotWide != (wide ^ wideMask) ||
            text != label || remote <= 0 || remote == getpid() || remote != serverPid ||
            caller != getpid() || uid != geteuid() || returned.get() != callback.get() ||
            callback->count != static_cast<unsigned>(seq) || callback->lastSequence != seq || callback->sender != remote ||
            fd < 0 || !transfer(fd, &response, sizeof(response), false) || response != payload + 1) {
            fprintf(stderr, "FAIL reply/callback/object/FD validation seq=%ld\n", static_cast<long>(seq)); return 1;
        }
        printf("CLIENT seq=%ld server=%ld scalar64+utf16+callback+object+fd=OK\n", static_cast<long>(seq), static_cast<long>(remote));
    }
    printf("PASS client: lookup/ping + 16 synchronous RPCs + 16 nested callbacks + 32 FD deliveries\n");
    return 0;
}

static int run_absent(const char *name)
{
    alarm(5);
    const sp<IServiceManager> sm = defaultServiceManager();
    for (unsigned i = 0; i < 30; ++i) {
        /* KitKat checkService() discards transact status. A NULL result
         * alone could therefore mean broken IPC rather than removal.
         * The C service manager replies with exactly uint32_t(0) when
         * absent, or one flat binder object while still registered. */
        Parcel data, reply;
        if (data.writeInterfaceToken(sm->getInterfaceDescriptor()) || data.writeString16(String16(name))) return 1;
        const status_t status = sm->asBinder()->transact(IServiceManager::CHECK_SERVICE_TRANSACTION, data, &reply);
        if (status) { fprintf(stderr, "FAIL death query transact=%ld\n", static_cast<long>(status)); return 1; }
        if (reply.dataSize() == sizeof(int32_t) && reply.objectsCount() == 0 && reply.readInt32() == 0) {
            printf("PASS service death cleanup: %s is absent (checked transaction/status/reply)\n", name);
            return 0;
        }
        if (reply.dataSize() != sizeof(::flat_binder_object) || reply.objectsCount() != 1 || reply.readStrongBinder() == NULL || reply.errorCheck()) {
            fprintf(stderr, "FAIL malformed death query response\n"); return 1;
        }
        usleep(100000);
    }
    fprintf(stderr, "FAIL dead service still registered after 3 seconds\n");
    return 1;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    if (!candidate_mapping()) { fprintf(stderr, "FAIL expected isolated sibling lib/libbinder.so\n"); return 1; }
    if (argc == 4 && !strcmp(argv[1], "--server")) {
        char *end;
        long fd = strtol(argv[3], &end, 10);
        if (*end || fd < 3 || fd > INT_MAX) return 2;
        return run_server(argv[2], static_cast<int>(fd));
    }
    if (argc == 3 && !strcmp(argv[1], "--client")) return run_client(argv[2]);
    if (argc == 3 && !strcmp(argv[1], "--absent")) return run_absent(argv[2]);
    fprintf(stderr, "Use the jason-binderprobe --run supervisor.\n");
    return 2;
}
