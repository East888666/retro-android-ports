LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE := camera.qcom
LOCAL_MODULE_TAGS := optional
LOCAL_MODULE_PATH := $(TARGET_OUT_SHARED_LIBRARIES)/hw
LOCAL_SRC_FILES := camera_hal.c image.c
LOCAL_C_INCLUDES := external/jpeg
LOCAL_CFLAGS := -std=gnu99 -Wall -Wextra -Werror
LOCAL_SHARED_LIBRARIES := libhardware liblog libjpeg
include $(BUILD_SHARED_LIBRARY)

include $(CLEAR_VARS)
LOCAL_MODULE := jason-camera-worker
LOCAL_MODULE_TAGS := optional
LOCAL_SRC_FILES := worker.c backend.c
LOCAL_C_INCLUDES := $(LOCAL_PATH)/../abi $(LOCAL_PATH)/../../hyb
LOCAL_CFLAGS := -std=gnu99 -Wall -Wextra -Werror
LOCAL_SHARED_LIBRARIES := libhyb libdl liblog
include $(BUILD_EXECUTABLE)

# Build a private libxml2 for libhyb. Keep the platform static module unchanged.
LOCAL_PATH := external/libxml2
include $(CLEAR_VARS)
LOCAL_MODULE := jason-camera-xml
LOCAL_MODULE_TAGS := optional
LOCAL_INSTALLED_MODULE_STEM := libxml2.so
LOCAL_MODULE_PATH := $(TARGET_OUT_SHARED_LIBRARIES)/jason
LOCAL_SRC_FILES := SAX.c entities.c encoding.c error.c parserInternals.c \
    parser.c tree.c hash.c list.c xmlIO.c xmlmemory.c uri.c valid.c xlink.c \
    HTMLparser.c HTMLtree.c debugXML.c xpath.c xpointer.c xinclude.c nanohttp.c \
    nanoftp.c DOCBparser.c catalog.c globals.c threads.c c14n.c xmlstring.c \
    xmlregexp.c xmlschemas.c xmlschemastypes.c xmlunicode.c xmlreader.c \
    relaxng.c dict.c SAX2.c legacy.c chvalid.c pattern.c xmlsave.c xmlmodule.c \
    xmlwriter.c schematron.c
LOCAL_C_INCLUDES := $(LOCAL_PATH)/include
LOCAL_CFLAGS := -Os -ffunction-sections -fdata-sections \
    -include vendor/xiaomi/jason/camera/legacy/xml_config.h
LOCAL_LDFLAGS := -Wl,--gc-sections,-soname,libxml2.so \
    -Wl,--version-script=vendor/xiaomi/jason/camera/legacy/xml_exports.map
LOCAL_ADDITIONAL_DEPENDENCIES := vendor/xiaomi/jason/camera/legacy/Android.mk \
    vendor/xiaomi/jason/camera/legacy/xml_exports.map
LOCAL_SYSTEM_SHARED_LIBRARIES := libc
LOCAL_SHARED_LIBRARIES := libm libdl
include $(BUILD_SHARED_LIBRARY)
