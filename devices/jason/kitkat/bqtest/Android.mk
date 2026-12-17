LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE := jason-bqtest
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := test.cpp
LOCAL_CFLAGS := -O2 -Wall -Wextra -Werror
LOCAL_SHARED_LIBRARIES := libgui libui libbinder libutils libcutils libEGL libGLESv2
include $(BUILD_EXECUTABLE)
