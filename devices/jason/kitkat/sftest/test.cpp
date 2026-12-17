/* SPDX-License-Identifier: Apache-2.0 */
/* Real AOSP KitKat SurfaceFlinger/SurfaceComposerClient. No framework/init.
 * Two layers, synchronous producer completion, capture AND fb0 verification.
 * The supervisor bounds all Binder/driver calls and owns daemon cleanup. */
#include <binder/IServiceManager.h>
#include <binder/Parcel.h>
#include <binder/ProcessState.h>
#include <android/native_window.h>
#include <gui/ISurfaceComposer.h>
#include <gui/Surface.h>
#include <gui/SurfaceComposerClient.h>
#include <ui/DisplayInfo.h>
#include <cutils/properties.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <linux/binder.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if BINDER_CURRENT_PROTOCOL_VERSION != 8
#error Apply the paired protocol-8 Binder patches first
#endif
using namespace android;
static const int W = 384, H = 512;
static int fail(const char *step, int code) {
    fprintf(stderr,"FAIL %s status=%d egl=0x%x\n",step,code,eglGetError()); return 1;
}
static bool mappings() {
    char exe[PATH_MAX], line[PATH_MAX+256], expected[PATH_MAX];
    ssize_t n=readlink("/proc/self/exe",exe,sizeof(exe)-1);
    if(n<=0 || n>=ssize_t(sizeof(exe)-1)) return false;
    exe[n]=0; char *slash=strrchr(exe,'/'); if(!slash) return false; *slash=0;
    const char *libs[]={"libbinder.so","libgui.so","libui.so"};
    bool found[3]={false,false,false},wrong=false;
    FILE *f=fopen("/proc/self/maps","r"); if(!f) return false;
    while(fgets(line,sizeof(line),f)) for(unsigned i=0;i<3;i++) {
        char suffix[64]; snprintf(suffix,sizeof(suffix),"/%s",libs[i]);
        if(!strstr(line,suffix)) continue;
        snprintf(expected,sizeof(expected),"%s/lib/%s",exe,libs[i]);
        char *path=strchr(line,'/'); if(!path) {wrong=true;continue;}
        path[strcspn(path,"\r\n")]=0;
        if(strcmp(path,expected)) wrong=true; else found[i]=true;
    }
    fclose(f);
    printf("MAPS pid=%d candidate binder/gui/ui=%d/%d/%d wrong=%d\n",getpid(),found[0],found[1],found[2],wrong);
    return found[0]&&found[1]&&found[2]&&!wrong;
}
static int absent(const char *name) {
    sp<IBinder> manager=defaultServiceManager()->asBinder();
    for(int i=0;i<30;i++) {
        Parcel data,reply;
        if(data.writeInterfaceToken(String16("android.os.IServiceManager")) || data.writeString16(String16(name))) return 1;
        status_t r=manager->transact(IBinder::FIRST_CALL_TRANSACTION+1,data,&reply);
        if(r) return fail("absence transaction",r);
        if(reply.dataSize()==4 && reply.objectsCount()==0 && reply.readInt32()==0 && !reply.errorCheck()) {
            printf("PASS service death cleanup: %s absent (checked transaction/status/reply)\n",name); return 0;
        }
        if(reply.dataSize()!=sizeof(::flat_binder_object) || reply.objectsCount()!=1 || reply.readStrongBinder()==NULL || reply.errorCheck()) return fail("absence reply",-1);
        usleep(100000);
    }
    return fail("service death timeout",-1);
}
struct Phase {int x,y; bool hidden,behind,cropped; float alpha;};
static Phase phase(int i) {
    Phase p={120,200,false,false,false,1.0f};
    if(i==1){p.x=480;p.y=850;}
    if(i==2){p.x=320;p.y=600;p.alpha=0.5f;}
    if(i==3){p.x=200;p.y=300;p.cropped=true;}
    if(i==4)p.hidden=true;
    if(i==5)p.behind=true;
    if(i==6){p.x=600;p.y=1200;}
    if(i==7){p.x=120;p.y=500;}
    return p;
}
static void background(int i,unsigned char *c) {
    static const unsigned char colours[8][3]={{0,0,255},{0,255,0},{255,0,0},{96,96,96},{255,255,255},{0,0,0},{0,0,255},{32,64,96}};
    memcpy(c,colours[i],3); c[3]=255;
}
static void foreground(int i,int q,unsigned char *c) {
    static const unsigned char colours[4][3]={{255,255,0},{0,255,255},{255,0,255},{255,0,0}};
    memcpy(c,colours[(q+i)%4],3);c[3]=255;
}
static void expected(int i,int x,int y,unsigned char *c) {
    Phase p=phase(i); background(i,c); x-=p.x;y-=p.y;
    if(p.hidden||p.behind||x<0||y<0||x>=W||y>=H) return;
    if(p.cropped&&(x<80||y<100||x>=280||y>=380)) return;
    unsigned char fg[4]; foreground(i,(y>=H/2)*2+(x>=W/2),fg);
    for(int k=0;k<3;k++)c[k]=int(fg[k]*p.alpha+c[k]*(1-p.alpha)+0.5f);
}
static bool check_pixels(int i,const unsigned char *data,int w,int h,int stride,
        const struct fb_var_screeninfo *fb) {
    /* Every active pixel, including edges. fb channel offsets may be BGRA. */
    for(int y=0;y<h;y++)for(int x=0;x<w;x++) {
        unsigned char want[4],got[4]; expected(i,x,y,want);
        const unsigned char *pixel=data+y*stride+x*4;
        if(fb) {
            uint32_t v;memcpy(&v,pixel,4);
            got[0]=(v>>fb->red.offset)&255;got[1]=(v>>fb->green.offset)&255;
            got[2]=(v>>fb->blue.offset)&255;got[3]=255;
        } else memcpy(got,pixel,4);
        for(int k=0;k<4;k++) if(abs(int(got[k])-int(want[k]))>3) {
            printf("RETRY %s phase=%d (%d,%d) got=%u,%u,%u,%u want=%u,%u,%u,%u\n",
                fb?"fb0":"capture",i,x,y,got[0],got[1],got[2],got[3],want[0],want[1],want[2],want[3]);
            return false;
        }
    }
    return true;
}
static bool save_ppm(const char *root,int i,const unsigned char *p,int w,int h,int stride) {
    char path[PATH_MAX];snprintf(path,sizeof(path),"%s/phase-%d.ppm",root,i);
    FILE *f=fopen(path,"wb");if(!f)return false;
    fprintf(f,"P6\n%d %d\n255\n",w,h);
    unsigned char *row=new unsigned char[w*3]; bool ok=true;
    for(int y=0;y<h&&ok;y++) {
        for(int x=0;x<w;x++)memcpy(row+x*3,p+y*stride+x*4,3);
        ok=fwrite(row,1,w*3,f)==size_t(w*3);
    }
    delete[] row; if(fclose(f))ok=false; return ok;
}
static bool paint(const sp<Surface>& surface,int i) {
    ANativeWindow_Buffer b;status_t r=surface->lock(&b,NULL);
    if(r||!b.bits||b.format!=HAL_PIXEL_FORMAT_RGBA_8888){fail("background lock",r);return false;}
    unsigned char c[4];background(i,c);
    for(int y=0;y<b.height;y++)for(int x=0;x<b.width;x++)memcpy(static_cast<unsigned char *>(b.bits)+(y*b.stride+x)*4,c,4);
    r=surface->unlockAndPost();if(r)fail("background post",r);return r==0;
}
static int layers(const char *root) {
    char value[PROPERTY_VALUE_MAX];
    property_get("ro.miui.ui.version.name",value,"");if(*value)return fail("MIUI allocator property must be unset",-1);
    property_get("persist.gralloc.fb_commit",value,"0");if(atoi(value))return fail("atomic backend enabled",-1);
    property_get("debug.jason.fb_pan",value,"0");if(atoi(value))return fail("PAN backend enabled",-1);
    sp<IBinder> binder;
    for(int i=0;i<120&&binder==NULL;i++){binder=defaultServiceManager()->checkService(String16("SurfaceFlinger"));if(binder==NULL)usleep(100000);}
    if(binder==NULL)return fail("SurfaceFlinger registration 12s timeout",-1);
    sp<ISurfaceComposer> composer=interface_cast<ISurfaceComposer>(binder);
    ProcessState::self()->startThreadPool();
    sp<SurfaceComposerClient> client=new SurfaceComposerClient;
    if(client->initCheck())return fail("composer client",client->initCheck());
    sp<IBinder> display=SurfaceComposerClient::getBuiltInDisplay(ISurfaceComposer::eDisplayIdMain);
    DisplayInfo info;status_t r=SurfaceComposerClient::getDisplayInfo(display,&info);
    if(r||info.w!=1080||info.h!=1920)return fail("display must be jason 1080x1920",r);
    printf("DISPLAY %ux%u fps=%.2f density=%.3f orientation=%u\n",info.w,info.h,info.fps,info.density,info.orientation);
    SurfaceComposerClient::unblankDisplay(display);
    sp<SurfaceControl> bg=client->createSurface(String8("jason-sf-background"),info.w,info.h,PIXEL_FORMAT_RGBA_8888);
    sp<SurfaceControl> fg=client->createSurface(String8("jason-sf-gpu-quadrants"),W,H,PIXEL_FORMAT_RGBA_8888);
    if(!SurfaceControl::isValid(bg)||!SurfaceControl::isValid(fg))return fail("create layers",-1);
    sp<Surface> bs=bg->getSurface(),fs=fg->getSurface();
    EGLDisplay d=eglGetDisplay(EGL_DEFAULT_DISPLAY);EGLint major,minor,count;
    if(!eglInitialize(d,&major,&minor))return fail("eglInitialize",-1);
    const EGLint attrs[]={EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
    EGLConfig cfg;if(!eglChooseConfig(d,attrs,&cfg,1,&count)||count!=1)return fail("eglChooseConfig",-1);
    const EGLint contextAttrs[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
    EGLContext ctx=eglCreateContext(d,cfg,EGL_NO_CONTEXT,contextAttrs);
    EGLSurface win=eglCreateWindowSurface(d,cfg,fs.get(),NULL);
    if(ctx==EGL_NO_CONTEXT||win==EGL_NO_SURFACE||!eglMakeCurrent(d,win,win,ctx))return fail("producer EGL window",-1);
    const char *renderer=reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    printf("GL_RENDERER %s\n",renderer?renderer:"NULL");
    if(!renderer||!strstr(renderer,"Adreno")||!strstr(renderer,"512"))return fail("GPU renderer",-1);
    int fd=open("/dev/graphics/fb0",O_RDONLY|O_CLOEXEC);struct fb_fix_screeninfo fix;struct fb_var_screeninfo var;
    if(fd<0||ioctl(fd,FBIOGET_FSCREENINFO,&fix)||ioctl(fd,FBIOGET_VSCREENINFO,&var))return fail("fb geometry",-errno);
    if(var.xres!=info.w||var.yres!=info.h||var.bits_per_pixel!=32||var.xoffset||
            var.red.length!=8||var.green.length!=8||var.blue.length!=8||
            fix.line_length<info.w*4||uint64_t(fix.line_length)*var.yres_virtual>fix.smem_len)return fail("fb bounds",-1);
    unsigned char *memory=static_cast<unsigned char *>(mmap(NULL,fix.smem_len,PROT_READ,MAP_SHARED,fd,0));
    if(memory==MAP_FAILED)return fail("fb mmap",-errno);
    for(int i=0;i<8;i++) {
        Phase p=phase(i);if(!paint(bs,i))return 1;
        glEnable(GL_SCISSOR_TEST);
        for(int q=0;q<4;q++) {
            unsigned char c[4];foreground(i,q,c);
            glScissor((q%2)*(W/2),(1-q/2)*(H/2),W/2,H/2);
            glClearColor(c[0]/255.f,c[1]/255.f,c[2]/255.f,1);glClear(GL_COLOR_BUFFER_BIT);
            unsigned char pixel[4];glReadPixels((q%2)*(W/2)+10,(1-q/2)*(H/2)+10,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel);
            if(memcmp(c,pixel,4)||glGetError()!=GL_NO_ERROR)return fail("producer quadrant",i);
        }
        glDisable(GL_SCISSOR_TEST);glFinish();
        if(!eglSwapBuffers(d,win))return fail("foreground swap",i);
        SurfaceComposerClient::openGlobalTransaction();
        r=bg->setLayer(100);r|=bg->setLayerStack(0);r|=bg->show();
        r|=fg->setLayer(p.behind?50:200);r|=fg->setLayerStack(0);r|=fg->setPosition(p.x,p.y);
        r|=fg->setAlpha(p.alpha);r|=fg->setCrop(p.cropped?Rect(80,100,280,380):Rect(W,H));
        r|=p.hidden?fg->hide():fg->show();
        SurfaceComposerClient::closeGlobalTransaction(true);
        if(r)return fail("layer transaction",r);
        usleep(200000);
        ScreenshotClient capture;bool captured=false,scanned=false;
        for(int tries=0;tries<12&&!captured;tries++) {
            r=capture.update(display);
            if(r||capture.getWidth()!=info.w||capture.getHeight()!=info.h||capture.getFormat()!=PIXEL_FORMAT_RGBA_8888||capture.getStride()<info.w)return fail("capture layout",r);
            captured=check_pixels(i,static_cast<const unsigned char *>(capture.getPixels()),info.w,info.h,capture.getStride()*4,NULL);
            if(!captured)usleep(100000);
        }
        if(!captured)return fail("composited capture pixel mismatch",i);
        for(int tries=0;tries<12&&!scanned;tries++) {
            if(ioctl(fd,FBIOGET_VSCREENINFO,&var)||(uint64_t(var.yoffset)+var.yres)*fix.line_length>fix.smem_len)return fail("fb yoffset bounds",-1);
            scanned=check_pixels(i,memory+var.yoffset*fix.line_length,info.w,info.h,fix.line_length,&var);
            if(!scanned)usleep(100000);
        }
        if(!scanned)return fail("scanout framebuffer mismatch",i);
        if(!save_ppm(root,i,static_cast<const unsigned char *>(capture.getPixels()),info.w,info.h,capture.getStride()*4))return fail("save capture",errno);
        printf("PASS phase=%d full capture + fb0 pixels; pos=%d,%d alpha=%.1f crop=%d hide=%d behind=%d yoffset=%u\n",i,p.x,p.y,p.alpha,p.cropped,p.hidden,p.behind,var.yoffset);
        usleep(1500000);
    }
    char path[PATH_MAX];snprintf(path,sizeof(path),"%s/surfaceflinger.dump",root);
    int dumpfd=open(path,O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC,0600);Vector<String16> args;
    if(dumpfd<0||binder->dump(dumpfd,args))return fail("SurfaceFlinger dump",-1);close(dumpfd);
    snprintf(path,sizeof(path),"%s/client.maps",root);
    FILE *maps=fopen("/proc/self/maps","r"),*saved=fopen(path,"w");char line[PATH_MAX+256];
    if(!maps||!saved)return fail("save maps",-1);
    while(fgets(line,sizeof(line),maps))fputs(line,saved);fclose(maps);fclose(saved);
    eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    eglDestroySurface(d,win);eglDestroyContext(d,ctx);eglTerminate(d);
    fs.clear();bs.clear();fg.clear();bg.clear();client->dispose();client.clear();
    munmap(memory,fix.smem_len);close(fd);
    printf("PASS layers: 8 EGL swaps, 32 producer checks, 8 full captures, 8 full fb0 checks; position/alpha/crop/hide/z-order; client layers disposed\n");
    return 0;
}
static sp<IBinder> wait_sf() {
    sp<IBinder> b;
    for(int i=0;i<120&&b==NULL;i++) {b=defaultServiceManager()->checkService(String16("SurfaceFlinger"));if(b==NULL)usleep(100000);}
    return b;
}
static bool save_rgb(const char *root,const char *name,const unsigned char *pixels,int stride) {
    char path[PATH_MAX];snprintf(path,sizeof(path),"%s/%s",root,name);
    FILE *f=fopen(path,"wb");if(!f)return false;
    fprintf(f,"P6\n1080 1920\n255\n");unsigned char row[1080*3];bool ok=true;
    for(int y=0;y<1920&&ok;y++) {
        for(int x=0;x<1080;x++)memcpy(row+x*3,pixels+y*stride+x*4,3);
        ok=fwrite(row,1,sizeof(row),f)==sizeof(row);
    }
    if(fclose(f))ok=false;return ok;
}
/* Observe the existing framework scene. Never create a SurfaceControl, commit
 * a transaction, write a property, or write/ioctl-post the framebuffer. */
static int observe_home(const char *root) {
    sp<IBinder> b=wait_sf();if(b==NULL)return fail("Home SF readiness",-1);
    ProcessState::self()->startThreadPool();
    sp<IBinder> display=SurfaceComposerClient::getBuiltInDisplay(ISurfaceComposer::eDisplayIdMain);
    DisplayInfo info;status_t r=SurfaceComposerClient::getDisplayInfo(display,&info);
    if(r||info.w!=1080||info.h!=1920)return fail("Home display layout",r);
    int fd=open("/dev/graphics/fb0",O_RDONLY|O_CLOEXEC);
    struct fb_fix_screeninfo fix;struct fb_var_screeninfo var;
    if(fd<0||ioctl(fd,FBIOGET_FSCREENINFO,&fix)||ioctl(fd,FBIOGET_VSCREENINFO,&var))return fail("Home fb open",-errno);
    if(var.xres!=1080||var.yres!=1920||var.xres_virtual<1080||var.xoffset||var.bits_per_pixel!=32||
            var.red.length!=8||var.green.length!=8||var.blue.length!=8||
            var.red.offset>24||var.green.offset>24||var.blue.offset>24||fix.line_length<4320||
            (uint64_t(var.yoffset)+1920)*fix.line_length>fix.smem_len)return fail("Home fb format",-1);
    unsigned char *memory=static_cast<unsigned char *>(mmap(NULL,fix.smem_len,PROT_READ,MAP_SHARED,fd,0));
    if(memory==MAP_FAILED)return fail("Home fb mapping",-errno);
    unsigned char *fb=new unsigned char[1080*1920*4];
    char path[PATH_MAX];snprintf(path,sizeof(path),"%s/home-surfaceflinger.dump",root);
    int dumpfd=open(path,O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC,0600);Vector<String16> args;
    if(dumpfd<0||b->dump(dumpfd,args))return fail("Home SF dump",-1);close(dumpfd);
    for(int i=0;i<3;i++) {
        bool matched=false;
        if(i)usleep(600000);
        for(int retry=0;retry<12&&!matched;retry++) {
            ScreenshotClient capture;r=capture.update(display);
            if(r||capture.getWidth()!=1080||capture.getHeight()!=1920||
                    capture.getFormat()!=PIXEL_FORMAT_RGBA_8888||capture.getStride()<1080)return fail("Home capture layout",r);
            if(ioctl(fd,FBIOGET_VSCREENINFO,&var)||var.xres!=1080||var.yres!=1920||var.xoffset||
                    (uint64_t(var.yoffset)+1920)*fix.line_length>fix.smem_len)return fail("Home fb geometry changed",-1);
            const unsigned char *pixels=static_cast<const unsigned char *>(capture.getPixels());
            unsigned equal=0,lit=0;uint64_t hash=1469598103934665603ULL;
            for(int y=0;y<1920;y++)for(int x=0;x<1080;x++) {
                uint32_t v;memcpy(&v,memory+(y+var.yoffset)*fix.line_length+x*4,4);
                unsigned char *out=fb+(y*1080+x)*4;
                out[0]=(v>>var.red.offset)&255;out[1]=(v>>var.green.offset)&255;out[2]=(v>>var.blue.offset)&255;out[3]=255;
                const unsigned char *p=pixels+(y*capture.getStride()+x)*4;
                if(!memcmp(p,out,3))equal++;
                if(p[0]>3||p[1]>3||p[2]>3)lit++;
                for(int c=0;c<3;c++){hash^=p[c];hash*=1099511628211ULL;}
            }
            struct fb_var_screeninfo after;
            if(ioctl(fd,FBIOGET_VSCREENINFO,&after))return fail("Home fb recheck",-errno);
            matched=equal==1080U*1920&&lit>50&&after.yoffset==var.yoffset;
            if(!matched){
                printf("WAIT home observer frame=%d retry=%d matched_pixels=%u lit=%u\n",i,retry,equal,lit);
                if(retry==11&&(!save_rgb(root,"home-failed.ppm",pixels,capture.getStride()*4)||
                        !save_rgb(root,"home-failed-fb.ppm",fb,4320)))return fail("save failed Home pair",errno);
                usleep(100000);continue;
            }
            char name[64];snprintf(name,sizeof(name),"home-%02d.ppm",i);
            if(!save_rgb(root,name,pixels,capture.getStride()*4))return fail("save Home capture",errno);
            snprintf(name,sizeof(name),"home-fb-%02d.ppm",i);
            if(!save_rgb(root,name,fb,4320))return fail("save Home framebuffer",errno);
            printf("PASS home observer frame=%d rgb_hash=%llx lit=%u matched_pixels=%u yoffset=%u\n",i,
                (unsigned long long)hash,lit,equal,var.yoffset);
        }
        if(!matched)return fail("Home capture/fb0 mismatch or blank",i);
    }
    delete[] fb;munmap(memory,fix.smem_len);close(fd);
    printf("PASS home observer: 3 read-only captures + 3 fb0 RGB matches; no layer/transaction/property writes\n");
    return 0;
}
static bool frame_stats(const unsigned char *p,int stride,uint64_t *hash,unsigned *lit) {
    *hash=1469598103934665603ULL;*lit=0;
    for(int y=0;y<1920;y++)for(int x=0;x<1080;x++) {
        const unsigned char *v=p+y*stride+x*4;
        bool inside=x>=412&&x<668&&y>=928&&y<992;
        bool bright=v[0]>3||v[1]>3||v[2]>3;
        if(bright&&!inside)return false;
        if(bright)(*lit)++;
        if(inside)for(int c=0;c<3;c++){*hash^=v[c];*hash*=1099511628211ULL;}
    }
    return *lit>50;
}
static int boot_watch(const char *root) {
    sp<IBinder> b=wait_sf();if(b==NULL)return fail("SF readiness",-1);
    char value[PROPERTY_VALUE_MAX];property_get("debug.sf.nobootanimation",value,"0");
    if(atoi(value))return fail("bootanimation disabled",-1);
    ProcessState::self()->startThreadPool();
    sp<IBinder> display=SurfaceComposerClient::getBuiltInDisplay(ISurfaceComposer::eDisplayIdMain);
    int fd=open("/dev/graphics/fb0",O_RDONLY|O_CLOEXEC);
    struct fb_fix_screeninfo fix;struct fb_var_screeninfo var;
    if(fd<0||ioctl(fd,FBIOGET_FSCREENINFO,&fix)||ioctl(fd,FBIOGET_VSCREENINFO,&var))return fail("fb open",-errno);
    if(var.xres!=1080||var.yres!=1920||var.bits_per_pixel!=32||var.xoffset||
            var.red.length!=8||var.green.length!=8||var.blue.length!=8||fix.line_length<4320)return fail("fb format",-1);
    unsigned char *memory=static_cast<unsigned char *>(mmap(NULL,fix.smem_len,PROT_READ,MAP_SHARED,fd,0));
    if(memory==MAP_FAILED)return fail("fb mapping",-errno);
    unsigned char *fb=new unsigned char[1080*1920*4];
    uint64_t previous[2]={0,0};unsigned changes[2]={0,0};
    for(int i=0;i<12;i++) {
        usleep(i==0?1500000:530000);
        ScreenshotClient capture;status_t r=capture.update(display);
        if(r||capture.getWidth()!=1080||capture.getHeight()!=1920||capture.getFormat()!=PIXEL_FORMAT_RGBA_8888||capture.getStride()<1080)return fail("boot capture",r);
        if(ioctl(fd,FBIOGET_VSCREENINFO,&var)||(uint64_t(var.yoffset)+1920)*fix.line_length>fix.smem_len)return fail("fb yoffset",-1);
        for(int y=0;y<1920;y++)for(int x=0;x<1080;x++) {
            uint32_t v;memcpy(&v,memory+(y+var.yoffset)*fix.line_length+x*4,4);
            unsigned char *out=fb+(y*1080+x)*4;
            out[0]=(v>>var.red.offset)&255;out[1]=(v>>var.green.offset)&255;out[2]=(v>>var.blue.offset)&255;out[3]=255;
        }
        uint64_t hash[2];unsigned lit[2];
        if(!frame_stats(static_cast<const unsigned char *>(capture.getPixels()),capture.getStride()*4,&hash[0],&lit[0])||
                !frame_stats(fb,4320,&hash[1],&lit[1]))return fail("built-in centered logo or scanout pixels",i);
        for(int k=0;k<2;k++){if(i&&previous[k]!=hash[k])changes[k]++;previous[k]=hash[k];}
        char name[64];snprintf(name,sizeof(name),"bootanim-%02d.ppm",i);
        if(!save_rgb(root,name,static_cast<const unsigned char *>(capture.getPixels()),capture.getStride()*4))return fail("save capture",errno);
        snprintf(name,sizeof(name),"bootanim-fb-%02d.ppm",i);
        if(!save_rgb(root,name,fb,4320))return fail("save framebuffer",errno);
        printf("PASS boot frame=%d capture_hash=%llx fb_hash=%llx lit=%u/%u yoffset=%u\n",i,
            (unsigned long long)hash[0],(unsigned long long)hash[1],lit[0],lit[1],var.yoffset);
    }
    if(changes[0]<5||changes[1]<5)return fail("animation must change over time",-1);
    char path[PATH_MAX];snprintf(path,sizeof(path),"%s/bootanimation.dump",root);
    int dumpfd=open(path,O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC,0600);Vector<String16> args;
    if(dumpfd<0||b->dump(dumpfd,args))return fail("animation dump",-1);close(dumpfd);
    if(property_set("service.bootanim.exit","1"))return fail("request graceful exit",-1);
    delete[] fb;munmap(memory,fix.smem_len);close(fd);
    printf("PASS boot observer: 12 captures + 12 fb0 frames, centered logo, temporal changes=%u/%u; exit requested\n",changes[0],changes[1]);
    return 0;
}
static int boot_gone(const char *root) {
    sp<IBinder> b=wait_sf();if(b==NULL)return fail("SF after animation",-1);
    char path[PATH_MAX];snprintf(path,sizeof(path),"%s/bootanimation-after.dump",root);
    int fd=open(path,O_RDWR|O_CREAT|O_TRUNC|O_CLOEXEC,0600);Vector<String16> args;
    if(fd<0||b->dump(fd,args))return fail("post-animation dump",-1);
    lseek(fd,0,SEEK_SET);char data[32768];ssize_t n=read(fd,data,sizeof(data)-1);close(fd);
    if(n<=0)return fail("read post-animation dump",-1);data[n]=0;
    if(strstr(data,"(BootAnimation)"))return fail("animation layer remains",-1);
    printf("PASS boot layer removed; SurfaceFlinger still alive\n");return 0;
}
int main(int argc,char **argv) {
    setvbuf(stdout,NULL,_IONBF,0);setvbuf(stderr,NULL,_IONBF,0);alarm(70);
    if(argc!=3||!mappings())return fail("usage/candidate mappings",-1);
    if(!strcmp(argv[1],"--layers"))return layers(argv[2]);
    if(!strcmp(argv[1],"--absent"))return absent(argv[2]);
    if(!strcmp(argv[1],"--wait-sf")){if(wait_sf()==NULL)return fail("SF readiness",-1);printf("PASS SF ready\n");return 0;}
    if(!strcmp(argv[1],"--observe-home"))return observe_home(argv[2]);
    if(!strcmp(argv[1],"--boot-watch"))return boot_watch(argv[2]);
    if(!strcmp(argv[1],"--boot-gone"))return boot_gone(argv[2]);
    return 2;
}
