LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE := jason-netdtest
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := supervisor.c
LOCAL_CFLAGS := -std=gnu99 -O2 -Wall -Wextra -Werror
include $(BUILD_EXECUTABLE)
