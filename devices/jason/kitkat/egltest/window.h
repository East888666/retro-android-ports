#ifndef JASON_EGLTEST_WINDOW_H
#define JASON_EGLTEST_WINDOW_H
#include <system/window.h>

/* Diagnostic-only synchronous framebuffer consumer; no Binder or compositor.
 * The caller owns one reference through EGL teardown. close returns an error
 * and retains storage if the driver still owns buffers/references.
 */
ANativeWindow *jason_test_window_open(void);
int jason_test_window_close(ANativeWindow *window, int expected_posts);
#endif
