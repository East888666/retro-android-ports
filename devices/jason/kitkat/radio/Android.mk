LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE := jason-qmi-ril
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := daemon.c ril.c sim.c sms.c voice.c ims.c imss.c qmi_transport.c qmi_protocol.c \
    data.c data_linux.c wds.c data_port.c rmnet.c rmnet_netlink.c ims_ipa.c nas.c
LOCAL_CFLAGS := -std=gnu99 -Wall -Wextra -Werror -DRIL_SHLIB
ifeq ($(JASON_IMS_DONOR),true)
LOCAL_SRC_FILES += ims_donor.c ims_donor_protocol.c dcm_runtime.c dcm.c ims_datad.c rmnet_address.c
LOCAL_CFLAGS += -DJASON_IMS_DONOR
endif
LOCAL_C_INCLUDES := hardware/ril/include system/core/include
LOCAL_SHARED_LIBRARIES := libril libcutils liblog
include $(BUILD_EXECUTABLE)

include $(CLEAR_VARS)
LOCAL_MODULE := jason-ims-probe
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := ims_probe.c ims.c imss.c nas.c wds.c pdc.c qmi_transport.c qmi_protocol.c
LOCAL_CFLAGS := -std=gnu99 -Wall -Wextra -Werror
LOCAL_SHARED_LIBRARIES := libcutils liblog
include $(BUILD_EXECUTABLE)

include $(CLEAR_VARS)
LOCAL_MODULE := jason-ims-bearer
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := ims_bearer.c ims.c wds.c data_port.c qmi_transport.c qmi_protocol.c
LOCAL_CFLAGS := -std=gnu99 -Wall -Wextra -Werror
LOCAL_SHARED_LIBRARIES := libcutils liblog
include $(BUILD_EXECUTABLE)

include $(CLEAR_VARS)
LOCAL_MODULE := jason-ims-dcm
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := ims_dcm.c dcm.c qmi_protocol.c rmnet.c rmnet_netlink.c rmnet_address.c \
    wds.c data_port.c ims.c ims_control.c qmi_transport.c ims_ipa.c
LOCAL_CFLAGS := -std=gnu99 -Wall -Wextra -Werror
LOCAL_SHARED_LIBRARIES := libcutils liblog
include $(BUILD_EXECUTABLE)

include $(CLEAR_VARS)
LOCAL_MODULE := jason-qmuxd
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := jason_qmuxd.c qmi_transport.c qmi_protocol.c
LOCAL_CFLAGS := -std=gnu99 -Wall -Wextra -Werror
LOCAL_C_INCLUDES := system/core/include
LOCAL_SHARED_LIBRARIES := libcutils liblog
include $(BUILD_EXECUTABLE)
