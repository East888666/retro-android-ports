# Xiaomi Mi Note 3 (jason), SDM660 / Adreno 512. Development AOSP KitKat.
# Full AOSP/data/DSP boot observed; Bluetooth port is now wired, camera remains open.
# Evidence: docs/devices/jason/{quirks,stock-system}.md, supplied 20.2.25 boot.
LOCAL_PATH := $(call my-dir)

TARGET_NO_BOOTLOADER := true
TARGET_NO_RADIOIMAGE := true
# No recovery device/fstab port exists. Bare make must not manufacture one
# or generate an install-recovery.sh payload from unrelated defaults.
TARGET_NO_RECOVERY := true
TARGET_PROVIDES_INIT_RC := true
TARGET_PREBUILT_KERNEL := vendor/xiaomi/jason/kernel

# KitKat is ARM32; the supplied ARM64 kernel enables CONFIG_COMPAT.
TARGET_ARCH := arm
TARGET_ARCH_VARIANT := armv7-a-neon
TARGET_CPU_VARIANT := cortex-a15
TARGET_CPU_ABI := armeabi-v7a
TARGET_CPU_ABI2 := armeabi
TARGET_CPU_SMP := true
# Avoid enabling KitKat's unrelated msm8974-era hardware/qcom modules.
# HAL/init lookup remains qcom via androidboot.hardware in the cmdline.
TARGET_BOARD_PLATFORM := jason
TARGET_BOARD_PLATFORM_GPU := qcom-adreno512
# Use Android 4.4 OpenGLRenderer/HWUI for app UI drawing through the tested
# Adreno EGL/GLES path. This does not add an HWC or a hardware video decoder.
USE_OPENGL_RENDERER := true
TARGET_OTA_ASSERT_DEVICE := jason

BOARD_KERNEL_BASE := 0x00000000
BOARD_KERNEL_PAGESIZE := 4096
BOARD_KERNEL_IMAGE_NAME := Image.gz-dtb
BOARD_MKBOOTIMG_ARGS := --kernel_offset 0x00008000 --ramdisk_offset 0x01000000 --second_offset 0x00f00000 --tags_offset 0x00000100
# Measured stock cmdline, with buildvariant=user changed to eng and without
# the unverified verifiedbootstate=green claim. The stock USB init identifies
# a800000.dwc3 and gates configfs on ro.boot.usbconfigfs; pass those hints
# explicitly so KitKat init and usbudc use the target controller.
BOARD_KERNEL_CMDLINE := console=ttyMSM0,115200,n8 androidboot.console=ttyMSM0 earlycon=msm_serial_dm,0xc170000 androidboot.hardware=qcom user_debug=31 msm_rtb.filter=0x37 ehci-hcd.park=3 lpm_levels.sleep_disabled=1 sched_enable_hmp=1 sched_enable_power_aware=1 service_locator.enable=1 swiotlb=1 firmware_class.path=/vendor/firmware_mnt/image loop.max_part=7 buildvariant=eng androidboot.selinux=permissive androidboot.usbconfigfs=true androidboot.usbcontroller=a800000.dwc3

TARGET_USERIMAGES_USE_EXT4 := true
BOARD_SYSTEMIMAGE_FILE_SYSTEM_TYPE := ext4
# Offline BUILD budget, NOT a measured live system partition size. Smaller
# than the supplied 5 GiB reference ext4; no userdata/cache/recovery image.
BOARD_SYSTEMIMAGE_PARTITION_SIZE := 2147483648
# Android 4.4's final size assertion requires this even for ext4. Offline
# diagnostic-build input only; not measured Jason eMMC erase/write geometry.
BOARD_FLASH_BLOCK_SIZE := 4096
# No guessed boot partition limit. Confirm live sizes before any deployment;
# the prep script verifies input identity, not the size/safety of a new boot.

TARGET_SYSTEM_PROP := vendor/xiaomi/jason/system.prop
# Preopt system jars/APKs at build time; ENG scans defer runtime dexopt.
WITH_DEXPREOPT := true
BOARD_USES_GENERIC_AUDIO := true
USE_CAMERA_STUB := true
# WCN3990 uses the jason KitKat H4/UART vendor HAL, not the legacy qcom SMD
# library. Do not set BOARD_HAVE_BLUETOOTH_QCOM: it builds a conflicting module.
BOARD_HAVE_BLUETOOTH := true
# Station WLAN source integration; firmware/QMI and on-device operation need
# verification. The audited ARM64 module's embedded name is wlan, NOT its
# filename qca_cld3_wlan.ko. init_module passes kernel bytes, not ARM32 code.
BOARD_WLAN_DEVICE := qcwcn
WPA_SUPPLICANT_VERSION := VER_0_8_X
BOARD_WPA_SUPPLICANT_DRIVER := NL80211
BOARD_WPA_SUPPLICANT_PRIVATE_LIB := lib_driver_cmd_qcwcn
BOARD_HOSTAPD_DRIVER := NL80211
# Pull in QCA's P2P/AP private nl80211 callbacks used by this hostapd source.
BOARD_HOSTAPD_PRIVATE_LIB := lib_driver_cmd_qcwcn
WIFI_DRIVER_FW_PATH_STA := "sta"
WIFI_DRIVER_FW_PATH_AP := "ap"
WIFI_DRIVER_FW_PATH_P2P := "p2p"
WIFI_DRIVER_MODULE_PATH := /system/lib/modules/qca_cld3_wlan.ko
WIFI_DRIVER_MODULE_NAME := wlan
WIFI_DRIVER_MODULE_ARG :=
WIFI_FIRMWARE_LOADER := jason-wifi-ready
# Physical audio/radio and the camera HAL remain open; Bluetooth is wired in
# source and still needs a matching build and controller test.
