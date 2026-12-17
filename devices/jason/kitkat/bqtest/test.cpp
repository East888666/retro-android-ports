/* SPDX-License-Identifier: Apache-2.0 */
/* Real KitKat BufferQueue and Surface, separate processes, no display service.
 * An explicit GraphicBufferAlloc avoids BufferQueue's default SF lookup.
 * All frames use synchronous CPU access / glFinish; this is not a fence test.
 */
#include <binder/Binder.h>
#include <binder/IPCThreadState.h>
#include <binder/IServiceManager.h>
#include <binder/Parcel.h>
#include <binder/ProcessState.h>
#include <gui/BufferItemConsumer.h>
#include <gui/GraphicBufferAlloc.h>
#include <gui/Surface.h>
#include <ui/GraphicBuffer.h>
#include <cutils/properties.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <linux/binder.h>
#include <sys/stat.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if BINDER_CURRENT_PROTOCOL_VERSION != 8
#error Apply the paired protocol-8 Binder patches first
#endif
typedef char check_wire[(sizeof(::flat_binder_object) == 24 && sizeof(binder_size_t) == 8 && sizeof(void *) == 4) ? 1 : -1];
using namespace android;
static const String16 token("retro.jason.IBufferQueueTest");
enum { GET_PRODUCER = IBinder::FIRST_CALL_TRANSACTION, VERIFY_FRAME, RESIZE, FINISH };
static const int frames = 12;
static const uint32_t usage = GRALLOC_USAGE_SW_READ_OFTEN | GRALLOC_USAGE_SW_WRITE_OFTEN |
        GRALLOC_USAGE_HW_RENDER | GRALLOC_USAGE_HW_TEXTURE;

static int fail(const char *step, int status)
{
    fprintf(stderr, "FAIL %s status=%d egl=0x%x\n", step, status, eglGetError());
    return 1;
}
static void dimensions(int seq, int *w, int *h)
{
    *w = seq <= 8 ? 256 : 320; *h = seq <= 8 ? 192 : 240;
}
static void colour(int seq, int half, unsigned char *out)
{
    out[0] = (seq * 37 + half * 83) % 256;
    out[1] = (seq * 67 + half * 41) % 256;
    out[2] = (seq * 19 + half * 137) % 256;
    out[3] = 255;
}
static bool near(const unsigned char *got, const unsigned char *want, int tolerance)
{
    for (int i = 0; i < 4; ++i) if (abs(int(got[i]) - int(want[i])) > tolerance) return false;
    return true;
}
static bool mappings(bool gpu)
{
    char exe[PATH_MAX], expected[PATH_MAX], line[PATH_MAX + 256];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0 || n >= ssize_t(sizeof(exe) - 1)) return false;
    exe[n] = 0;
    char *slash = strrchr(exe, '/');
    if (!slash || strlen(exe) > PATH_MAX - 64) return false;
    *slash = 0;
    const char *libs[] = {"libbinder.so", "libgui.so", "libui.so"};
    bool found[3] = {false,false,false}, wrong = false;
    bool egl = false, gles = false, hyb = false, gralloc = false;
    FILE *file = fopen("/proc/self/maps", "r");
    if (!file) return false;
    while (fgets(line, sizeof(line), file)) {
        for (unsigned i = 0; i < 3; ++i) {
            char suffix[64]; snprintf(suffix, sizeof(suffix), "/%s", libs[i]);
            if (!strstr(line, suffix)) continue;
            snprintf(expected, sizeof(expected), "%s/lib/%s", exe, libs[i]);
            char *path = strchr(line, '/');
            if (!path) { wrong = true; continue; }
            path[strcspn(path, "\r\n")] = 0;
            if (strcmp(path, expected)) { fprintf(stderr,"FAIL mapping %s\n",path); wrong = true; }
            else found[i] = true;
        }
        if (strstr(line,"/system/lib/egl/libEGL_adreno.so")) egl = true;
        if (strstr(line,"/system/lib/egl/libGLESv2_adreno.so")) gles = true;
        if (strstr(line,"/system/lib/libhyb.so")) hyb = true;
        if (strstr(line,"/system/lib/hw/gralloc.qcom.so")) gralloc = true;
    }
    fclose(file);
    printf("MAPS pid=%d candidate binder/gui/ui=%d/%d/%d wrong=%d gpu=%d/%d/%d gralloc=%d\n",
            getpid(),found[0],found[1],found[2],wrong,egl,gles,hyb,gralloc);
    return found[0] && found[1] && found[2] && !wrong && (!gpu || (egl && gles && hyb && gralloc));
}
static bool handle_info(const char *role, int seq, const sp<GraphicBuffer>& b)
{
    if (b == NULL || b->initCheck() || !b->handle) return false;
    const native_handle_t *h = b->handle;
    if (h->version != sizeof(native_handle_t) || h->numFds != 2 || h->numInts != 24) return false;
    struct stat s[2];
    for (int i = 0; i < 2; ++i) if (fstat(h->data[i], &s[i])) return false;
    printf("HANDLE %s pid=%d seq=%d %dx%d stride=%d usage=0x%x fds=%d,%d ino=%llu,%llu\n",
            role,getpid(),seq,b->width,b->height,b->stride,b->usage,h->data[0],h->data[1],
            (unsigned long long)s[0].st_ino,(unsigned long long)s[1].st_ino);
    uint64_t prod,cons;
    memcpy(&prod,reinterpret_cast<const char *>(h)+0x60,sizeof(prod));
    memcpy(&cons,reinterpret_cast<const char *>(h)+0x68,sizeof(cons));
    printf("QTI flags=0x%x producer_usage=0x%llx consumer_usage=0x%llx\n",
            h->data[3],(unsigned long long)prod,(unsigned long long)cons);
    return true;
}

class Gate : public BBinder {
public:
    Gate() : count(0), lastFrame(0), caller(0), finished(false) {
        sp<IGraphicBufferAlloc> alloc = new GraphicBufferAlloc;
        queue = new BufferQueue(alloc);
        consumer = new BufferItemConsumer(queue, GRALLOC_USAGE_SW_READ_OFTEN, 1);
        consumer->setName(String8("jason-cross-process"));
        consumer->setDefaultBufferSize(256,192);
    }
    sp<BufferQueue> queue;
    sp<BufferItemConsumer> consumer;
    int count;
    uint64_t lastFrame;
    pid_t caller;
    bool finished;
protected:
    virtual status_t onTransact(uint32_t code, const Parcel& data, Parcel *reply, uint32_t flags) {
        if (code < GET_PRODUCER || code > FINISH) return BBinder::onTransact(code,data,reply,flags);
        if (!data.enforceInterface(token)) return PERMISSION_DENIED;
        const pid_t pid = IPCThreadState::self()->getCallingPid();
        if (!caller && code == GET_PRODUCER) caller = pid;
        if (pid <= 0 || pid == getpid() || pid != caller || finished) return PERMISSION_DENIED;
        if (code == GET_PRODUCER) {
            if (data.dataAvail()) return BAD_VALUE;
            reply->writeInt32(getpid());
            sp<IGraphicBufferProducer> producer = queue;
            return reply->writeStrongBinder(producer->asBinder());
        }
        if (code == FINISH) {
            if (data.dataAvail() || count != frames) return BAD_VALUE;
            BufferItemConsumer::BufferItem extra;
            if (consumer->acquireBuffer(&extra,0,false) != BufferItemConsumer::NO_BUFFER_AVAILABLE) return BAD_VALUE;
            consumer->abandon(); finished = true;
            printf("PASS consumer: %d full-buffer checks, increasing frame numbers/timestamps, empty queue, abandon\n",count);
            return reply->writeInt32(count);
        }
        if (code == RESIZE) {
            if (data.dataAvail() || count != 8) return BAD_VALUE;
            const status_t r = consumer->setDefaultBufferSize(320,240);
            return r ? r : reply->writeInt32(count);
        }
        int seq = data.readInt32(), w, h;
        dimensions(seq,&w,&h);
        if (data.errorCheck() || data.dataAvail() || seq != count + 1 || seq > frames) return BAD_VALUE;
        BufferItemConsumer::BufferItem item;
        status_t r = consumer->acquireBuffer(&item,0,false);
        if (r) { fail("acquireBuffer",r); return r; }
        if (item.mGraphicBuffer == NULL || item.mFence == NULL) return BAD_VALUE;
        r = item.mFence->wait(3000);
        if (r) { fail("consumer fence",r); return r; }
        sp<GraphicBuffer> b = item.mGraphicBuffer;
        if (!handle_info("consumer",seq,b) || b->width != w || b->height != h ||
                b->format != HAL_PIXEL_FORMAT_RGBA_8888 || b->stride < w ||
                item.mFrameNumber <= lastFrame || item.mTimestamp != int64_t(seq)*1000000) return BAD_VALUE;
        void *memory = NULL;
        r = b->lock(GRALLOC_USAGE_SW_READ_OFTEN,&memory);
        if (r || !memory) { fail("consumer lock",r); return BAD_VALUE; }
        bool good = true;
        unsigned char want[2][4]; colour(seq,0,want[0]); colour(seq,1,want[1]);
        const unsigned char *bytes = static_cast<unsigned char *>(memory);
        for (int y = 0; y < h && good; ++y) for (int x = 0; x < w; ++x) {
            const unsigned char *pixel = bytes + (y*b->stride+x)*4;
            if (!near(pixel,want[x >= w/2],seq <= 4 ? 0 : 2)) {
                fprintf(stderr,"FAIL consumer pixel seq=%d (%d,%d) got=%u,%u,%u,%u want=%u,%u,%u,%u\n",
                        seq,x,y,pixel[0],pixel[1],pixel[2],pixel[3],want[x>=w/2][0],want[x>=w/2][1],want[x>=w/2][2],want[x>=w/2][3]);
                good = false; break;
            }
        }
        r = b->unlock();
        if (r || !good) return BAD_VALUE;
        lastFrame = item.mFrameNumber;
        const int slot = item.mBuf;
        const int64_t timestamp = item.mTimestamp;
        r = consumer->releaseBuffer(item,Fence::NO_FENCE);
        if (r) return r;
        ++count;
        printf("CONSUMED seq=%d kind=%s pixels=%d frame=%llu timestamp=%lld slot=%d OK\n",
                seq,seq<=4?"CPU":"GPU",w*h,(unsigned long long)lastFrame,
                (long long)timestamp,slot);
        return reply->writeInt32(seq);
    }
};

static bool control(const sp<IBinder>& gate, int code, int seq)
{
    Parcel data, reply;
    if (data.writeInterfaceToken(token) || (code == VERIFY_FRAME && data.writeInt32(seq))) return false;
    const status_t r = gate->transact(code,data,&reply);
    if (r) { fail("control transaction",r); return false; }
    const int got = reply.readInt32();
    return !reply.errorCheck() && !reply.dataAvail() && got == seq;
}

static int cpu_frames(const sp<IBinder>& gate, const sp<IGraphicBufferProducer>& producer)
{
    IGraphicBufferProducer::QueueBufferOutput output;
    sp<IBinder> life = new BBinder;
    status_t r = producer->connect(life,NATIVE_WINDOW_API_CPU,false,&output);
    if (r || (r = producer->setBufferCount(3))) return fail("CPU connect/count",r);
    sp<GraphicBuffer> buffers[BufferQueue::NUM_BUFFER_SLOTS];
    for (int seq = 0; seq <= 4; ++seq) {
        int slot = -1;
        sp<Fence> fence;
        r = producer->dequeueBuffer(&slot,&fence,false,256,192,HAL_PIXEL_FORMAT_RGBA_8888,usage);
        if (r < 0 || slot < 0 || slot >= BufferQueue::NUM_BUFFER_SLOTS || fence == NULL) return fail("CPU dequeue",r);
        if (fence->wait(3000)) return fail("CPU dequeue fence",-1);
        if ((r & IGraphicBufferProducer::BUFFER_NEEDS_REALLOCATION) || buffers[slot] == NULL) {
            r = producer->requestBuffer(slot,&buffers[slot]);
            if (r || !handle_info("producer imported",seq,buffers[slot])) return fail("requestBuffer/import",r);
        }
        if (!seq) { producer->cancelBuffer(slot,Fence::NO_FENCE); printf("CANCEL slot=%d; next dequeue must recover\n",slot); continue; }
        sp<GraphicBuffer> b = buffers[slot];
        void *memory = NULL;
        if ((r = b->lock(GRALLOC_USAGE_SW_WRITE_OFTEN,&memory)) || !memory) return fail("producer CPU lock",r);
        unsigned char want[2][4]; colour(seq,0,want[0]); colour(seq,1,want[1]);
        unsigned char *bytes = static_cast<unsigned char *>(memory);
        for (int y = 0; y < b->height; ++y) for (int x = 0; x < b->width; ++x)
            memcpy(bytes+(y*b->stride+x)*4,want[x>=b->width/2],4);
        if ((r = b->unlock())) return fail("producer CPU unlock",r);
        IGraphicBufferProducer::QueueBufferInput input(int64_t(seq)*1000000,false,
                Rect(0,0,256,192),NATIVE_WINDOW_SCALING_MODE_FREEZE,0,false,Fence::NO_FENCE);
        if ((r = producer->queueBuffer(slot,input,&output))) return fail("CPU queueBuffer",r);
        if (!control(gate,VERIFY_FRAME,seq)) return fail("CPU verify",seq);
    }
    r = producer->disconnect(NATIVE_WINDOW_API_CPU);
    return r ? fail("CPU disconnect",r) : 0;
}

class TracedSurface : public Surface {
public:
    TracedSurface(const sp<IGraphicBufferProducer>& producer) : Surface(producer,false) {}
protected:
    virtual int setUsage(uint32_t flags) {
        printf("SURFACE setUsage=0x%x\n",flags);
        return Surface::setUsage(flags);
    }
};

static int gpu_frames(const sp<IBinder>& gate, const sp<IGraphicBufferProducer>& producer)
{
    sp<Surface> surface = new TracedSurface(producer);
    ANativeWindow *window = surface.get();
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major,minor,count,visual;
    if (d == EGL_NO_DISPLAY || !eglInitialize(d,&major,&minor) || !eglBindAPI(EGL_OPENGL_ES_API)) return fail("EGL initialize",-1);
    const EGLint attrs[] = {EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
    EGLConfig configs[128],config = NULL;
    if (!eglChooseConfig(d,attrs,configs,128,&count)) return fail("EGL configs",-1);
    for (int i=0;i<count;++i) if (eglGetConfigAttrib(d,configs[i],EGL_NATIVE_VISUAL_ID,&visual) && visual == HAL_PIXEL_FORMAT_RGBA_8888) { config=configs[i];break; }
    if (!config) return fail("RGBA config",-1);
    const EGLint contextAttrs[] = {EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
    EGLContext context = eglCreateContext(d,config,EGL_NO_CONTEXT,contextAttrs);
    if (context == EGL_NO_CONTEXT || native_window_set_buffers_dimensions(window,256,192) || native_window_set_usage(window,usage)) return fail("GPU context/window",-1);
    EGLSurface s = eglCreateWindowSurface(d,config,(EGLNativeWindowType)window,NULL);
    if (s == EGL_NO_SURFACE || !eglMakeCurrent(d,s,s,context)) return fail("real Surface EGL window",-1);
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    printf("GPU pid=%d EGL=%d.%d renderer=%s real android::Surface remote BufferQueue\n",getpid(),major,minor,renderer?renderer:"<null>");
    if (!renderer || !strstr(renderer,"Adreno") || !strstr(renderer,"512") || !mappings(true)) return fail("hardware/maps",-1);
    glDisable(GL_DITHER); glDisable(GL_BLEND);
    for (int seq=5;seq<=frames;++seq) {
        int w,h; dimensions(seq,&w,&h);
        if (seq == 9) {
            /* Recreate the EGL surface so the first rendered buffer has the
             * new geometry; changing dimensions alone leaves a dequeued old one. */
            if (!eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT) || !eglDestroySurface(d,s) ||
                    !control(gate,RESIZE,8) ||
                    native_window_set_buffers_dimensions(window,w,h)) return fail("resize destroy/window",seq);
            s=eglCreateWindowSurface(d,config,(EGLNativeWindowType)window,NULL);
            if (s==EGL_NO_SURFACE || !eglMakeCurrent(d,s,s,context)) return fail("resize EGL surface",seq);
        }
        EGLint ew=-1,eh=-1;
        if (!eglQuerySurface(d,s,EGL_WIDTH,&ew) || !eglQuerySurface(d,s,EGL_HEIGHT,&eh) || ew!=w || eh!=h) {
            fprintf(stderr,"FAIL surface geometry seq=%d got=%dx%d want=%dx%d\n",seq,ew,eh,w,h);
            return 1;
        }
        if (native_window_set_buffers_timestamp(window,int64_t(seq)*1000000)) return fail("timestamp",seq);
        glViewport(0,0,w,h); glEnable(GL_SCISSOR_TEST);
        unsigned char want[2][4]; colour(seq,0,want[0]); colour(seq,1,want[1]);
        for (int half=0;half<2;++half) {
            glScissor(half*w/2,0,w/2,h);
            glClearColor(want[half][0]/255.0f,want[half][1]/255.0f,want[half][2]/255.0f,1);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        glFinish();
        for (int half=0;half<2;++half) {
            unsigned char got[4]; glReadPixels(w/4+half*w/2,h/2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,got);
            if (glGetError()!=GL_NO_ERROR || !near(got,want[half],2)) return fail("GPU local pixels",seq);
        }
        unsigned char *readback=static_cast<unsigned char *>(malloc(w*h*4));
        if (!readback) return fail("GPU readback allocation",seq);
        glReadPixels(0,0,w,h,GL_RGBA,GL_UNSIGNED_BYTE,readback);
        bool good=glGetError()==GL_NO_ERROR;
        for (int y=0;y<h && good;++y) for (int x=0;x<w;++x) {
            const unsigned char *pixel=readback+(y*w+x)*4;
            if (!near(pixel,want[x>=w/2],2)) {
                fprintf(stderr,"FAIL GPU full readback seq=%d (%d,%d) got=%u,%u,%u,%u\n",
                        seq,x,y,pixel[0],pixel[1],pixel[2],pixel[3]);good=false;break;
            }
        }
        free(readback);
        if (!good) return fail("GPU full readback",seq);
        printf("GPU FULL seq=%d pixels=%d OK\n",seq,w*h);
        if (!eglSwapBuffers(d,s) || !control(gate,VERIFY_FRAME,seq)) return fail("GPU swap/remote full readback",seq);
        printf("SWAP seq=%d %dx%d GPU checks=2 consumer full readback=OK\n",seq,w,h);
    }
    if (!eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT) || !eglDestroySurface(d,s) ||
            !eglDestroyContext(d,context) || !eglTerminate(d) || !eglReleaseThread()) return fail("EGL cleanup",-1);
    surface.clear();
    return 0;
}

static int server(const char *name,int fd)
{
    alarm(40);
    sp<Gate> gate = new Gate;
    status_t r = defaultServiceManager()->addService(String16(name),gate);
    if (r) return fail("register",r);
    printf("SERVER pid=%d service=%s explicit local GraphicBufferAlloc; no SurfaceFlinger lookup\n",getpid(),name);
    char ready='R';
    if (write(fd,&ready,1)!=1) return fail("ready",errno);
    close(fd);
    IPCThreadState::self()->joinThreadPool();
    return 1;
}
static int client(const char *name)
{
    alarm(24);
    sp<IBinder> gate=defaultServiceManager()->checkService(String16(name));
    if (gate == NULL || gate->remoteBinder()==NULL || gate->pingBinder()) return fail("remote gate",-1);
    Parcel data,reply;
    if (data.writeInterfaceToken(token)) return 1;
    status_t r=gate->transact(GET_PRODUCER,data,&reply);
    if (r) return fail("get producer",r);
    pid_t other=reply.readInt32();
    sp<IBinder> binder=reply.readStrongBinder();
    if (reply.errorCheck() || reply.dataAvail() || other<=0 || other==getpid() || binder==NULL || binder->remoteBinder()==NULL) return fail("separate remote producer",-1);
    sp<IGraphicBufferProducer> producer=interface_cast<IGraphicBufferProducer>(binder);
    printf("CLIENT pid=%d consumer_pid=%d BpGraphicBufferProducer remote=YES\n",getpid(),other);
    if (producer==NULL || cpu_frames(gate,producer) || gpu_frames(gate,producer) || !control(gate,FINISH,frames)) return 1;
    printf("PASS client: 4 CPU frames + 8 real-Surface EGL swaps, 16 GPU pixel checks, 12 remote full-buffer checks, cancel/redequeue, resize, disconnect/abandon\n");
    return 0;
}
static int absent(const char *name)
{
    alarm(5);
    sp<IServiceManager> sm=defaultServiceManager();
    for (int i=0;i<30;++i) {
        Parcel data,reply;
        if (data.writeInterfaceToken(sm->getInterfaceDescriptor()) || data.writeString16(String16(name))) return 1;
        status_t r=sm->asBinder()->transact(IServiceManager::CHECK_SERVICE_TRANSACTION,data,&reply);
        if (r) return fail("absence transaction",r);
        if (reply.dataSize()==sizeof(int32_t) && reply.objectsCount()==0 && reply.readInt32()==0) {
            printf("PASS service death cleanup: %s absent (checked transaction/status/reply)\n",name);return 0;
        }
        if (reply.dataSize()!=sizeof(::flat_binder_object) || reply.objectsCount()!=1 || reply.readStrongBinder()==NULL || reply.errorCheck()) return fail("absence reply",-1);
        usleep(100000);
    }
    return fail("dead service remains",-1);
}
int main(int argc,char **argv)
{
    setvbuf(stdout,NULL,_IONBF,0);setvbuf(stderr,NULL,_IONBF,0);
    char value[PROPERTY_VALUE_MAX]; property_get("ro.miui.ui.version.name",value,"");
    if (*value || !mappings(false)) return fail("requires AOSP allocator ABI and isolated binder/gui/ui",-1);
    if (argc==4 && !strcmp(argv[1],"--server")) {
        char *end;long fd=strtol(argv[3],&end,10);
        return !*end && fd>=3 && fd<=INT_MAX ? server(argv[2],int(fd)) : 2;
    }
    if (argc==3 && !strcmp(argv[1],"--client")) return client(argv[2]);
    if (argc==3 && !strcmp(argv[1],"--absent")) return absent(argv[2]);
    fprintf(stderr,"Use jason-binderprobe --run-bq ABSOLUTE_BUNDLE_DIRECTORY\n");return 2;
}
