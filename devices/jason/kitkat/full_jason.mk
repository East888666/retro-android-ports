# Full AOSP KitKat development product. This does not reproduce MIUI V5.
# Export JASON_BOOT_FRAMEWORK=false before lunch for the old init/ADB baseline.
# KitKat imports this product before envsetup.mk resolves output paths.
# Scope the default to this product; preserve explicit output/cache layouts.
ifeq ($(TARGET_PRODUCT),full_jason)
ifeq ($(strip $(OUT_DIR)$(OUT_DIR_COMMON_BASE)),)
OUT_DIR := out-jason-full-integrated
endif
endif
JASON_BOOT_FRAMEWORK ?= true
JASON_INCLUDE_FBPRESENTD ?= false
# The full framework product packages the reduced HAL1 camera stage by default.
JASON_LEGACY_CAMERA ?= true
# Keep donor ARM32 libraries outside the platform linker's search paths.
jason-donor-lib-dest = $(patsubst vendor/lib/%,system/vendor/lib/jason/%,$(patsubst system/lib/%,system/lib/jason/%,$(1)))
ifeq ($(JASON_BOOT_FRAMEWORK),true)
JASON_ENABLE_GRAPHICS ?= true
JASON_STAGE_GRAPHICS_CANDIDATES ?= true
ifneq ($(JASON_ENABLE_GRAPHICS),true)
$(error Framework boot requires JASON_ENABLE_GRAPHICS=true)
endif
ifeq ($(JASON_INCLUDE_FBPRESENTD),true)
$(error Full framework product uses verified PUT scanout; unset JASON_INCLUDE_FBPRESENTD)
endif
$(call inherit-product, $(SRC_TARGET_DIR)/product/full_base.mk)
JASON_INIT_RC := init.rc
else ifeq ($(JASON_BOOT_FRAMEWORK),false)
$(call inherit-product, $(SRC_TARGET_DIR)/product/core.mk)
JASON_INIT_RC := init.stage1.rc
else
$(error JASON_BOOT_FRAMEWORK must be true or false)
endif
$(call inherit-product, frameworks/native/build/phone-xhdpi-2048-dalvik-heap.mk)

PRODUCT_NAME := full_jason
PRODUCT_DEVICE := jason
PRODUCT_MODEL := Mi Note 3
PRODUCT_BRAND := Xiaomi
PRODUCT_MANUFACTURER := Xiaomi

# full_base.mk -> generic_no_telephony.mk -> chromium.mk already adds this.
# Only core.mk needs it explicitly; duplicate overlays redeclare attrs.xml.
ifeq ($(JASON_BOOT_FRAMEWORK),false)
PRODUCT_PACKAGE_OVERLAYS += frameworks/webview/chromium/overlay
endif

PRODUCT_PACKAGES += adbd toolbox mksh logcat
# The KitKat Bluedroid package brings its framework app and legacy HAL; the
# device HAL module is the local WCN3990 port, loaded from /system/lib.
PRODUCT_PACKAGES += Bluetooth bluetooth.default libbt-vendor
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.bluetooth.xml:system/etc/permissions/android.hardware.bluetooth.xml \
    frameworks/native/data/etc/android.hardware.bluetooth_le.xml:system/etc/permissions/android.hardware.bluetooth_le.xml \
    vendor/xiaomi/jason/init.jason.bluetooth.rc:root/init.jason.bluetooth.rc \
    vendor/xiaomi/jason/bluetooth/mountpoint:system/vendor/bt_firmware/.jason-mountpoint
# Device-named maps override Generic.kl without changing external keyboards.
PRODUCT_COPY_FILES += \
    vendor/xiaomi/jason/keylayout/synaptics_dsx.kl:system/usr/keylayout/synaptics_dsx.kl \
    vendor/xiaomi/jason/keylayout/uinput-goodix.kl:system/usr/keylayout/uinput-goodix.kl
PRODUCT_COPY_FILES += \
    vendor/xiaomi/jason/keylayout/uinput-goodix.idc:system/usr/idc/uinput-goodix.idc
ifeq ($(JASON_BOOT_FRAMEWORK),false)
# core.mk omits generic_no_telephony.mk's framework keyboard maps.
PRODUCT_COPY_FILES += \
    frameworks/base/data/keyboards/Generic.kl:system/usr/keylayout/Generic.kl \
    frameworks/base/data/keyboards/Generic.kcm:system/usr/keychars/Generic.kcm \
    frameworks/base/data/keyboards/Virtual.kcm:system/usr/keychars/Virtual.kcm
endif

ifeq ($(JASON_BOOT_FRAMEWORK),true)
# Persist Android data/media on the measured ext4 userdata without formatting.
# Export JASON_DATA_MODE=tmpfs before lunch for the disposable baseline.
JASON_DATA_MODE ?= userdata
ifeq ($(JASON_DATA_MODE),userdata)
JASON_STORAGE_RC := init.jason.storage.userdata.rc
else ifeq ($(JASON_DATA_MODE),tmpfs)
JASON_STORAGE_RC := init.jason.storage.tmpfs.rc
else
$(error JASON_DATA_MODE must be userdata or tmpfs)
endif
PRODUCT_PACKAGE_OVERLAYS := vendor/xiaomi/jason/overlay $(PRODUCT_PACKAGE_OVERLAYS)
PRODUCT_COPY_FILES += \
    vendor/xiaomi/jason/$(JASON_STORAGE_RC):root/init.jason.storage.rc \
    vendor/xiaomi/jason/storage/data-ready.sh:system/etc/jason/data-ready.sh
# dlopen/JNI dependencies are not all discoverable from DT_NEEDED.
# Use the same Java bootstrap path generated in init.environ.rc for every
# daemon; never append the diagnostic probe to the product BOOTCLASSPATH.
PRODUCT_PACKAGES += \
    app_process dalvikvm dexopt libdvm libandroid_servers \
    libmedia_jni libsoundpool libjavacore libjavacrypto \
    librs_jni libRSDriver libaudioeffect_jni libjhead_jni \
    libvideoeditor_jni libFFTEm \
    mediaserver audio_policy.default local_time.default \
    power.default lights.qcom keystore keystore.default libsoftkeymaster \
    netd ndc vold vdc sdcard iptables ip6tables ip tc \
    jason-bootdisplay jason-rtc-restore
include vendor/xiaomi/jason/audio/product.mk
# KitKat requires a codec registry even with all software OMX libraries
# installed. The release's goldfish list contains only OMX.google codecs;
# do not advertise Pie Qualcomm codecs to the old Stagefright framework.
PRODUCT_COPY_FILES += \
    device/generic/goldfish/camera/media_codecs.xml:system/etc/media_codecs.xml
# The isolated HAL1 worker requires the separately staged, reduced sensor profile.
ifeq ($(JASON_LEGACY_CAMERA),true)
include vendor/xiaomi/jason/camera/legacy/product.mk
else
PRODUCT_COPY_FILES += vendor/xiaomi/jason/camera/legacy/init.disabled.rc:root/init.jason.camera.rc
endif
# These override the generic product's config at the same destinations;
# Android 4.4 uses the first PRODUCT_COPY_FILES source per destination.
PRODUCT_COPY_FILES := \
    vendor/xiaomi/jason/$(JASON_AUDIO_INIT):root/init.jason.audio.rc \
    vendor/xiaomi/jason/$(JASON_AUDIO_POLICY):system/etc/audio_policy.conf \
    vendor/xiaomi/jason/frameworktest/audio_effects.conf:system/etc/audio_effects.conf \
    $(PRODUCT_COPY_FILES)
PRODUCT_PROPERTY_OVERRIDES += persist.jason.keepawake=1

# KitKat SoftapController starts hostapd and netd starts dnsmasq; RF SoftAP
# remains a handset verification gate. mtpd is retained for VPN, not MTP.
PRODUCT_PACKAGES += wpa_supplicant wpa_cli hostapd hostapd_cli dnsmasq dhcpcd dhcpcd.conf dhcpcd-run-hooks 20-dns.conf 95-configured
PRODUCT_PACKAGES += mtpd
PRODUCT_PROPERTY_OVERRIDES += wifi.interface=wlan0
include vendor/xiaomi/jason/peripherals/product.mk
include vendor/xiaomi/jason/home/product.mk
include vendor/xiaomi/jason/radio/product.mk
JASON_WIFI_DIR := vendor/xiaomi/jason-wifi
ifeq ($(wildcard $(JASON_WIFI_DIR)/qca_cld3_wlan.ko),)
$(error Stage audited WLAN inputs with scripts/stage-jason-wifi.py before full_jason)
endif
ifeq ($(wildcard $(JASON_WIFI_DIR)/WCNSS_qcom_cfg.ini),)
$(error Missing staged Jason WLAN configuration)
endif
PRODUCT_COPY_FILES += \
    vendor/xiaomi/jason/init.jason.wifi.rc:root/init.jason.wifi.rc \
    vendor/xiaomi/jason/wifi/ready.sh:system/etc/wifi/jason-ready.sh \
    frameworks/native/data/etc/android.hardware.wifi.xml:system/etc/permissions/android.hardware.wifi.xml \
    $(JASON_WIFI_DIR)/qca_cld3_wlan.ko:system/lib/modules/qca_cld3_wlan.ko \
    $(JASON_WIFI_DIR)/WCNSS_qcom_cfg.ini:system/vendor/etc/wifi/WCNSS_qcom_cfg.ini \
    $(JASON_WIFI_DIR)/WCNSS_qcom_cfg.ini:system/vendor/firmware_mnt/image/wlan/qca_cld/WCNSS_qcom_cfg.ini
endif
# Development root ADB stays available independently of the /data mount.
PRODUCT_DEFAULT_PROPERTY_OVERRIDES += \
    ro.secure=0 \
    ro.adb.secure=0 \
    ro.debuggable=1 \
    ro.jason.usb.configfs=1 \
    persist.sys.usb.config=mtp,adb

PRODUCT_COPY_FILES += \
    vendor/xiaomi/jason/$(JASON_INIT_RC):root/init.rc \
    vendor/xiaomi/jason/init.qcom.rc:root/init.qcom.rc \
    vendor/xiaomi/jason/init.qcom.usb.rc:root/init.qcom.usb.rc \
    vendor/xiaomi/jason/ueventd.qcom.rc:root/ueventd.qcom.rc \
    vendor/xiaomi/jason/fstab.qcom:root/fstab.qcom \
    vendor/xiaomi/jason/usbudc.sh:root/sbin/usbudc.sh

# Full mode installs the verified GPU/PUT path by default; stage 1 is opt-in.
ifeq ($(JASON_ENABLE_GRAPHICS),true)
ifneq ($(JASON_STAGE_GRAPHICS_CANDIDATES),true)
$(error JASON_ENABLE_GRAPHICS=true requires JASON_STAGE_GRAPHICS_CANDIDATES=true)
endif
PRODUCT_PACKAGES += libhyb hybtest libEGL_adreno libGLESv1_CM_adreno libGLESv2_adreno gralloc.qcom
PRODUCT_PACKAGES += jason-fbtest jason-egltest
# PAN improves Settings scrolling; desktop frame pacing still needs a trace.
PRODUCT_PROPERTY_OVERRIDES += \
    ro.hardware.egl=adreno \
    persist.gralloc.fb_commit=0 \
    debug.jason.fb_pan=1
endif

# The optional static ARM64 presenter is built separately. Its service is
# disabled and must be started manually after checking target MDSS UAPI.
ifeq ($(JASON_INCLUDE_FBPRESENTD),true)
ifneq ($(JASON_ENABLE_GRAPHICS),true)
$(error JASON_INCLUDE_FBPRESENTD=true requires JASON_ENABLE_GRAPHICS=true)
endif
ifeq ($(wildcard vendor/xiaomi/jason-bin/bin/fbpresentd),)
$(error Build jason fbpresentd before JASON_INCLUDE_FBPRESENTD=true)
endif
PRODUCT_COPY_FILES += \
    vendor/xiaomi/jason-bin/bin/fbpresentd:system/bin/fbpresentd \
    vendor/xiaomi/jason/init.jason.graphics.rc:root/init.jason.graphics.rc
endif

# libhyb loads the Pie graphics libraries from the Jason library directories.
ifeq ($(JASON_STAGE_GRAPHICS_CANDIDATES),true)
JASON_HYB_DIR := vendor/xiaomi/jason-hyb
# Pie libhardware looks up the vendor HAL by its original suffix.
# KitKat ignores this per-module key and keeps using gralloc.qcom.so.
PRODUCT_PROPERTY_OVERRIDES += ro.hardware.gralloc=sdm660
ifeq ($(wildcard $(JASON_HYB_DIR)/root/vendor/lib/hw/gralloc.sdm660.so),)
$(error Prepare jason graphics candidates before JASON_STAGE_GRAPHICS_CANDIDATES=true)
endif
PRODUCT_COPY_FILES += \
    $(foreach f,$(shell cd $(JASON_HYB_DIR)/root && find system/lib vendor/lib -type f -print),$(JASON_HYB_DIR)/root/$(f):$(call jason-donor-lib-dest,$(f))) \
    $(foreach f,$(notdir $(wildcard $(JASON_HYB_DIR)/root/vendor/firmware/*)),$(JASON_HYB_DIR)/root/vendor/firmware/$(f):system/vendor/firmware_mnt/image/$(f))
endif
