LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE := jason-bootdisplay
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := BootDisplay.java
LOCAL_DEX_PREOPT := false
include $(BUILD_JAVA_LIBRARY)
