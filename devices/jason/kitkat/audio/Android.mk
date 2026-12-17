LOCAL_PATH := $(call my-dir)

# Installed with JASON_AUDIO_SPEAKER=true (the full-product default).
# Explicit false retains the discard fallback for diagnostics.
include $(CLEAR_VARS)
LOCAL_MODULE := audio.primary.qcom
LOCAL_MODULE_PATH := $(TARGET_OUT_SHARED_LIBRARIES)/hw
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := audio_hw.c speaker_route.c
LOCAL_CFLAGS := -Werror=implicit-function-declaration
LOCAL_C_INCLUDES := external/tinyalsa/include $(LOCAL_PATH)/../hyb
LOCAL_SHARED_LIBRARIES := liblog libcutils libtinyalsa libhyb
include $(BUILD_SHARED_LIBRARY)
