/* Platform EGL/GLES2 dispatch -> jason shims -> Pie Adreno -> native-window
 * queue -> verified synchronous CPU-copy framebuffer PUT backend.
 * This is not a SurfaceFlinger/HWC or MIUI framework test.
 */
#include "window.h"
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <cutils/properties.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static volatile sig_atomic_t interrupted;
static const char *patterns[] = { "red", "green", "blue", "white", "black", "yellow triangle on grey" };
static const unsigned char colours[6][4] = {
    {255,0,0,255}, {0,255,0,255}, {0,0,255,255}, {255,255,255,255},
    {0,0,0,255}, {255,255,0,255}
};
static void on_signal(int sig) { interrupted = sig; }
static int number(const char *s, int min, int max)
{
    char *end;
    errno = 0;
    long value = strtol(s, &end, 10);
    return errno || end == s || *end || value < min || value > max ? -1 : (int)value;
}
static void usage(const char *name)
{
    printf("Usage: %s [--cycles 1..5] [--hold-ms 100..3000]\n"
           "Default: 2 cycles, red/green/blue/white/black/yellow shader triangle.\n"
           "Uses platform EGL/GLES2 and installed jason shims; no direct libhyb calls.\n"
           "Requires idle stage-1 display and copy/PUT backend. Panel may blank on exit.\n", name);
}
static int egl_fail(const char *step)
{
    fprintf(stderr, "FAIL %s EGL error=0x%x\n", step, eglGetError());
    return 1;
}
static int gl_check(const char *step)
{
    GLenum error = glGetError();
    if (!error) return 0;
    fprintf(stderr, "FAIL %s GL error=0x%x\n", step, error);
    return 1;
}
static GLuint shader(GLenum type, const char *source)
{
    GLuint object = glCreateShader(type);
    GLint ok = 0;
    if (!object) return 0;
    glShaderSource(object, 1, &source, NULL);
    glCompileShader(object);
    glGetShaderiv(object, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024]; GLsizei length = 0;
        glGetShaderInfoLog(object, sizeof(log) - 1, &length, log);
        log[length] = 0;
        fprintf(stderr, "FAIL shader type=0x%x: %s\n", type, log);
        glDeleteShader(object);
        return 0;
    }
    return object;
}
static GLuint program(void)
{
    GLuint v = shader(GL_VERTEX_SHADER, "attribute vec2 position; void main() { gl_Position=vec4(position,0.0,1.0); }");
    GLuint f = shader(GL_FRAGMENT_SHADER, "precision mediump float; void main() { gl_FragColor=vec4(1.0,1.0,0.0,1.0); }");
    GLuint p = v && f ? glCreateProgram() : 0;
    GLint ok = 0;
    if (p) {
        glAttachShader(p, v); glAttachShader(p, f);
        glBindAttribLocation(p, 0, "position"); glLinkProgram(p);
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[1024]; GLsizei length = 0;
            glGetProgramInfoLog(p, sizeof(log) - 1, &length, log); log[length] = 0;
            fprintf(stderr, "FAIL program link: %s\n", log);
            glDeleteProgram(p); p = 0;
        }
    }
    if (v) glDeleteShader(v);
    if (f) glDeleteShader(f);
    return p;
}
static int read_pixel(int x, int y, const unsigned char *want)
{
    unsigned char got[4] = {0,0,0,0};
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, got);
    int bad = gl_check("glReadPixels");
    for (int i = 0; i < 4; i++)
        if (abs((int)got[i] - want[i]) > 4) bad = 1;
    printf("PIXEL (%d,%d) got=%u,%u,%u,%u want=%u,%u,%u,%u %s\n", x, y,
           got[0],got[1],got[2],got[3],want[0],want[1],want[2],want[3],bad ? "FAIL" : "OK");
    return bad;
}
static int shim_maps(void)
{
    FILE *file = fopen("/proc/self/maps", "r");
    char line[1024];
    int egl = 0, gles = 0, hyb = 0;
    if (!file) { perror("/proc/self/maps"); return 1; }
    while (fgets(line, sizeof(line), file)) {
        if (strstr(line, "/system/lib/egl/libEGL_adreno.so")) egl = 1;
        if (strstr(line, "/system/lib/egl/libGLESv2_adreno.so")) gles = 1;
        if (strstr(line, "/system/lib/libhyb.so")) hyb = 1;
        if (strstr(line, "libEGL") || strstr(line, "libGLES") ||
            strstr(line, "libhyb.so") || strstr(line, "gralloc.")) printf("MAP %s", line);
    }
    fclose(file);
    if (egl && gles && hyb) return 0;
    fprintf(stderr, "REFUSED: expected installed shims not all mapped (EGL=%d GLES2=%d hyb=%d)\n", egl, gles, hyb);
    return 1;
}

int main(int argc, char **argv)
{
    int cycles = 2, hold_ms = 1000, result = 1, swaps = 0, current = 0;
    EGLDisplay d = EGL_NO_DISPLAY;
    EGLSurface s = EGL_NO_SURFACE;
    EGLContext c = EGL_NO_CONTEXT;
    ANativeWindow *window = NULL;
    GLuint p = 0;
    EGLint major, minor, count, width, height, visual;
    EGLConfig config = NULL;
    static const EGLint attributes[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE,8, EGL_GREEN_SIZE,8, EGL_BLUE_SIZE,8, EGL_ALPHA_SIZE,8,
        EGL_DEPTH_SIZE,0, EGL_STENCIL_SIZE,0, EGL_SAMPLES,0, EGL_NONE
    };
    static const EGLint context_attributes[] = { EGL_CONTEXT_CLIENT_VERSION,2, EGL_NONE };
    setvbuf(stdout, NULL, _IONBF, 0); setvbuf(stderr, NULL, _IONBF, 0);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--help")) { usage(argv[0]); return 0; }
        if (!strcmp(argv[i], "--cycles") && i + 1 < argc) cycles = number(argv[++i], 1, 5);
        else if (!strcmp(argv[i], "--hold-ms") && i + 1 < argc) hold_ms = number(argv[++i], 100, 3000);
        else { usage(argv[0]); return 2; }
    }
    if (cycles < 0 || hold_ms < 0) { usage(argv[0]); return 2; }
    signal(SIGINT, on_signal); signal(SIGTERM, on_signal);
    printf("jason-egltest pid=%d: platform EGL/GLES2 window test\n", getpid());
    static const char *props[] = { "ro.hardware", "ro.hardware.egl", "ro.hardware.gralloc",
        "ro.miui.ui.version.name", "persist.gralloc.fb_commit", "debug.jason.fb_pan" };
    for (unsigned i = 0; i < sizeof(props)/sizeof(*props); i++) {
        char value[PROPERTY_VALUE_MAX]; property_get(props[i], value, "");
        printf("%s=%s\n", props[i], *value ? value : "<unset>");
    }
    printf("STEP window open / paired HAL identity\n");
    window = jason_test_window_open();
    if (!window) { fprintf(stderr, "FAIL window open\n"); goto done; }
    printf("STEP eglGetDisplay / eglInitialize [platform dispatch]\n");
    d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (d == EGL_NO_DISPLAY || !eglInitialize(d, &major, &minor)) { egl_fail("eglInitialize"); goto done; }
    printf("EGL %d.%d vendor=%s version=%s\n", major, minor, eglQueryString(d,EGL_VENDOR), eglQueryString(d,EGL_VERSION));
    if (!eglBindAPI(EGL_OPENGL_ES_API)) { egl_fail("eglBindAPI"); goto done; }
    printf("STEP eglChooseConfig RGBA8888 window ES2\n");
    EGLConfig configs[128];
    if (!eglChooseConfig(d, attributes, configs, 128, &count)) { egl_fail("eglChooseConfig"); goto done; }
    for (int i = 0; i < count; i++) {
        if (!eglGetConfigAttrib(d, configs[i], EGL_NATIVE_VISUAL_ID, &visual)) { egl_fail("EGL_NATIVE_VISUAL_ID"); goto done; }
        if (visual == 1) { config = configs[i]; break; } /* HAL_PIXEL_FORMAT_RGBA_8888 */
    }
    if (!config) { fprintf(stderr, "FAIL no RGBA8888 visual among %d configs\n", count); goto done; }
    printf("STEP eglCreateContext ES2\n");
    c = eglCreateContext(d, config, EGL_NO_CONTEXT, context_attributes);
    if (c == EGL_NO_CONTEXT) { egl_fail("eglCreateContext"); goto done; }
    printf("STEP eglCreateWindowSurface\n");
    s = eglCreateWindowSurface(d, config, (EGLNativeWindowType)window, NULL);
    if (s == EGL_NO_SURFACE) { egl_fail("eglCreateWindowSurface"); goto done; }
    printf("STEP eglMakeCurrent\n");
    if (!eglMakeCurrent(d, s, s, c)) { egl_fail("eglMakeCurrent"); goto done; }
    current = 1;
    const char *vendor = (const char *)glGetString(GL_VENDOR);
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    const char *version = (const char *)glGetString(GL_VERSION);
    printf("GL_VENDOR=%s\nGL_RENDERER=%s\nGL_VERSION=%s\n", vendor ? vendor : "<null>",
           renderer ? renderer : "<null>", version ? version : "<null>");
    if (!vendor || !strstr(vendor,"Qualcomm") || !renderer || !strstr(renderer,"Adreno") ||
        !strstr(renderer,"512") || shim_maps()) { fprintf(stderr,"FAIL expected jason hardware/shim path\n"); goto done; }
    if (!eglQuerySurface(d,s,EGL_WIDTH,&width) || !eglQuerySurface(d,s,EGL_HEIGHT,&height)) { egl_fail("eglQuerySurface"); goto done; }
    int native_width = 0, native_height = 0;
    if (window->query(window,NATIVE_WINDOW_WIDTH,&native_width) ||
        window->query(window,NATIVE_WINDOW_HEIGHT,&native_height) ||
        width != native_width || height != native_height || width < 16 || height < 16) {
        fprintf(stderr,"FAIL window/surface dimensions\n"); goto done;
    }
    printf("SURFACE %dx%d\nSTEP compile/link GLES2 triangle\n",width,height);
    p = program();
    if (!p || gl_check("shader program")) goto done;
    glViewport(0,0,width,height); glDisable(GL_DITHER); glDisable(GL_BLEND); glDisable(GL_SCISSOR_TEST);
    printf("WATCH PHONE: red -> green -> blue -> white -> black -> YELLOW TRIANGLE on grey (%d cycles)\n",cycles);
    for (int frame = 0; frame < cycles*6 && !interrupted; frame++) {
        int pattern = frame % 6;
        printf("STEP render frame=%d pattern=%s\n",frame+1,patterns[pattern]);
        if (pattern < 5) {
            glClearColor(colours[pattern][0]/255.0f,colours[pattern][1]/255.0f,colours[pattern][2]/255.0f,1);
            glClear(GL_COLOR_BUFFER_BIT);
        } else {
            static const GLfloat vertices[] = {-0.75f,-0.75f, 0.75f,-0.75f, 0,0.75f};
            glClearColor(0.25f,0.25f,0.25f,1); glClear(GL_COLOR_BUFFER_BIT);
            glUseProgram(p); glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,0,vertices);
            glEnableVertexAttribArray(0); glDrawArrays(GL_TRIANGLES,0,3); glDisableVertexAttribArray(0);
        }
        glFinish(); /* deterministic bringup test, not a performance benchmark */
        if (gl_check("render/glFinish") || read_pixel(width/2,height/2,colours[pattern])) goto done;
        if (pattern == 5) {
            static const unsigned char grey[] = {64,64,64,255};
            if (read_pixel(width/16,height/16,grey)) goto done;
        }
        printf("STEP eglSwapBuffers frame=%d\n",frame+1);
        if (!eglSwapBuffers(d,s)) { egl_fail("eglSwapBuffers"); goto done; }
        swaps++;
        printf("SWAP OK frame=%d pattern=%s\n",frame+1,patterns[pattern]);
        struct timespec delay = { hold_ms/1000, (hold_ms%1000)*1000000L };
        while (!interrupted && nanosleep(&delay,&delay) < 0 && errno == EINTR) {}
    }
    result = interrupted ? 128 + interrupted : 0;
done:
    printf("STEP EGL cleanup swaps=%d\n",swaps);
    if (current && p) glDeleteProgram(p);
    if (current && !eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT)) result = egl_fail("unbind");
    if (s != EGL_NO_SURFACE && !eglDestroySurface(d,s)) result = egl_fail("eglDestroySurface");
    if (c != EGL_NO_CONTEXT && !eglDestroyContext(d,c)) result = egl_fail("eglDestroyContext");
    if (d != EGL_NO_DISPLAY && !eglTerminate(d)) result = egl_fail("eglTerminate");
    if (!eglReleaseThread()) result = egl_fail("eglReleaseThread");
    if (window && jason_test_window_close(window,swaps)) result = 1;
    if (!result) printf("PASS API/pixels: %d window swaps. Confirm visible changing colours AND yellow triangle separately.\n",swaps);
    return result;
}
