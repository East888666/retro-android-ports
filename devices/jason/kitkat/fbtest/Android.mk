LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE := jason-fbtest
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := fbtest.c
LOCAL_CFLAGS := -std=gnu99 -O2 -Wall -Wextra -Werror
LOCAL_SHARED_LIBRARIES := libhardware libcutils libdl
include $(BUILD_EXECUTABLE)
