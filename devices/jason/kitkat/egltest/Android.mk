LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE := jason-egltest
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := egltest.c window.c
LOCAL_CFLAGS := -std=gnu99 -O2 -Wall -Wextra -Werror
LOCAL_SHARED_LIBRARIES := libEGL libGLESv2 libhardware libcutils libdl libsync
include $(BUILD_EXECUTABLE)
