LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE := jason-rtc-restore
LOCAL_SRC_FILES := rtc_restore.c
LOCAL_CFLAGS := -std=gnu99 -Wall -Wextra -Werror
LOCAL_SHARED_LIBRARIES := liblog
LOCAL_MODULE_TAGS := optional
include $(BUILD_EXECUTABLE)
