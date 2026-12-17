# Stage the pinned sensor stack separately from the checked-in device tree.
JASON_CAMERA_STAGE := vendor/xiaomi/jason-camera
ifeq ($(wildcard $(JASON_CAMERA_STAGE)/manifest.json),)
$(error Stage Jason legacy HAL inputs with scripts/stage-jason-camera.py --legacy-hal)
endif
ifeq ($(shell grep -c '"profile": "legacy-hal"' $(JASON_CAMERA_STAGE)/manifest.json),0)
$(error Jason camera staging must use --legacy-hal)
endif
ifeq ($(wildcard $(JASON_CAMERA_STAGE)/root/vendor/lib/libois_jason_bu63169_semco.so),)
$(error Restage Jason legacy camera inputs to include the main rear OIS module)
endif
ifneq ($(wildcard $(JASON_CAMERA_STAGE)/root/system/lib/libxml2.so $(JASON_CAMERA_STAGE)/root/system/lib/libicuuc.so),)
$(error Move the old Jason camera stage aside and restage --legacy-hal without donor libxml2/ICU)
endif
PRODUCT_PACKAGES += camera.qcom jason-camera-worker jason-camera-xml
PRODUCT_COPY_FILES += \
    $(foreach f,$(shell cd $(JASON_CAMERA_STAGE)/root && find system/lib vendor/lib -type f -print),$(JASON_CAMERA_STAGE)/root/$(f):$(call jason-donor-lib-dest,$(f))) \
    $(foreach f,$(notdir $(wildcard $(JASON_CAMERA_STAGE)/system/vendor/etc/camera/*.xml)),$(JASON_CAMERA_STAGE)/system/vendor/etc/camera/$(f):system/vendor/etc/camera/$(f)) \
    $(JASON_CAMERA_STAGE)/firmware/cpp_firmware_v1_12_0.fw:system/vendor/firmware_mnt/image/cpp_firmware_v1_12_0.fw \
    vendor/xiaomi/jason/camera/legacy/init.rc:root/init.jason.camera.rc \
    vendor/xiaomi/jason/camera/legacy/camera-launcher.sh:system/etc/jason/camera-launcher.sh \
    vendor/xiaomi/jason/camera/legacy/media_profiles.xml:system/etc/media_profiles.xml \
    frameworks/native/data/etc/android.hardware.camera.autofocus.xml:system/etc/permissions/android.hardware.camera.autofocus.xml \
    frameworks/native/data/etc/android.hardware.camera.front.xml:system/etc/permissions/android.hardware.camera.front.xml
