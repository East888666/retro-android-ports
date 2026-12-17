/* libhyb: loads newer-Android libraries (ARM 32-bit) into a KitKat process.
 * On jason the newer side is the MIUI 20.2.25 (Android 9) vendor closure staged under
 * HYB_ROOT: the real Adreno 512 driver, the QTI gralloc1, and their dependencies.
 * Their libc/libm/libdl/liblog/libcutils/libz imports resolve to KitKat's libraries, completed
 * by hooks (hooks.c); everything else is loaded by libhyb itself from the root. */
#ifndef HYB_H
#define HYB_H
#include "../graphics_config.h"
#ifdef __cplusplus
extern "C" {
#endif

/* The installed layout uses HYB_ROOT. Other roots use vendor/lib and system/lib. */
void hyb_set_root(const char *root);
void *hyb_dlopen(const char *name, int flags);
void *hyb_dlsym(void *handle, const char *symbol);
int hyb_dlclose(void *handle);
const char *hyb_dlerror(void);

#ifdef __cplusplus
}
#endif
#endif
