LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE := jason-frameworktest
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := supervisor.c
LOCAL_CFLAGS := -std=gnu99 -O2 -Wall -Wextra -Werror
include $(BUILD_EXECUTABLE)

include $(CLEAR_VARS)
LOCAL_MODULE := jason-frameworkprobe
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := FrameworkProbe.java FrameworkQuery.java NetworkQuery.java MediaQuery.java KeystoreQuery.java AppForkQuery.java DisplaySession.java
LOCAL_JAVA_LIBRARIES := conscrypt
LOCAL_DEX_PREOPT := false
include $(BUILD_JAVA_LIBRARY)
