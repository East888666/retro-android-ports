LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE := jason-camera-probe
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := camera_probe.c
LOCAL_CFLAGS := -std=gnu99 -Wall -Wextra
LOCAL_SHARED_LIBRARIES := libhyb
include $(BUILD_EXECUTABLE)
