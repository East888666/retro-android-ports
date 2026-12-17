# KitKat gralloc (module 0.2 + allocator + framebuffer) on top of the MIUI 20.2.25 QTI
# gralloc1 (the SDM660 gralloc module) loaded by libhyb
LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
# Stock jason boots androidboot.hardware=qcom. This is the KitKat wrapper;
# the Pie gralloc.sdm660.so stays isolated under /system/vendor/lib/jason/hw.
LOCAL_MODULE := gralloc.qcom
LOCAL_MODULE_PATH := $(TARGET_OUT_SHARED_LIBRARIES)/hw
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := gralloc.c
LOCAL_CFLAGS := -std=gnu99 -O2 -Wall -Wno-unused-parameter
LOCAL_SHARED_LIBRARIES := libhyb libcutils liblog
include $(BUILD_SHARED_LIBRARY)
