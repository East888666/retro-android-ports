LOCAL_PATH := $(call my-dir)

# The probe/supervisor deliberately has no libbinder dependency. It can
# inspect protocol 7 or 8 before the candidate C++ runtime is loaded.
include $(CLEAR_VARS)
LOCAL_MODULE := jason-binderprobe
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := probe.c
LOCAL_CFLAGS := -std=gnu99 -O2 -Wall -Wextra -Werror
include $(BUILD_EXECUTABLE)

include $(CLEAR_VARS)
LOCAL_MODULE := jason-bindertest
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := test.cpp
LOCAL_CFLAGS := -O2 -Wall -Wextra -Werror
LOCAL_SHARED_LIBRARIES := libbinder libutils
include $(BUILD_EXECUTABLE)
