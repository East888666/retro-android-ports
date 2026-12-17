LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
# KitKat's libhardware selects this using androidboot.hardware=qcom.
LOCAL_MODULE := lights.qcom
LOCAL_MODULE_PATH := $(TARGET_OUT_SHARED_LIBRARIES)/hw
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := lights.c
LOCAL_CFLAGS := -std=gnu99 -Wall -Wextra -Werror
LOCAL_SHARED_LIBRARIES := liblog
include $(BUILD_SHARED_LIBRARY)
