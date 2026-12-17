LOCAL_PATH := $(call my-dir)

# Reuse this checkout's already-patched protocol-8 Binder transport. Do not
# duplicate an old binder.c or change the platform's regular service manager.
include $(CLEAR_VARS)
LOCAL_MODULE := jason-vndservicemanager
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := vnd_manager.c vnd_binder.c
LOCAL_C_INCLUDES := frameworks/native/cmds/servicemanager
LOCAL_SHARED_LIBRARIES := liblog
include $(BUILD_EXECUTABLE)

include $(CLEAR_VARS)
LOCAL_MODULE := jason-peripheral-check
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := check.c ipc.c vnd_binder.c
LOCAL_C_INCLUDES := frameworks/native/cmds/servicemanager
LOCAL_SHARED_LIBRARIES := liblog
include $(BUILD_EXECUTABLE)

include $(CLEAR_VARS)
LOCAL_MODULE := jason-logd-bridge
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := logd_bridge.c
LOCAL_CFLAGS := -std=gnu99 -Wall -Wextra -Werror
LOCAL_SHARED_LIBRARIES := libcutils liblog
include $(BUILD_EXECUTABLE)

include $(CLEAR_VARS)
LOCAL_MODULE := jason-cnss-launch
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := cnss_launch.c
LOCAL_CFLAGS := -std=gnu99 -Wall -Wextra -Werror
LOCAL_SHARED_LIBRARIES := liblog
include $(BUILD_EXECUTABLE)

include $(CLEAR_VARS)
LOCAL_MODULE := jason-pm-launch
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := cnss_launch.c
LOCAL_CFLAGS := -std=gnu99 -Wall -Wextra -Werror -DJASON_PM_SERVICE
LOCAL_SHARED_LIBRARIES := liblog
include $(BUILD_EXECUTABLE)

# Installed as a manual read-only diagnostic; no automatic modem vote/query.
include $(CLEAR_VARS)
LOCAL_MODULE := jason-radio-probe
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := radio_probe.c ipc.c
LOCAL_CFLAGS := -std=gnu99 -Wall -Wextra -Werror
LOCAL_SHARED_LIBRARIES := libcutils liblog
include $(BUILD_EXECUTABLE)
