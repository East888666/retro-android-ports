# Called only by full_jason's framework branch. Startup is requested by
# Wi-Fi loading or sys.jason.periph.enable=1; installation alone does not vote.
JASON_PERIPHERAL_DIR := vendor/xiaomi/jason-peripherals
ifeq ($(wildcard $(JASON_PERIPHERAL_DIR)/manifest.json),)
$(error Stage Jason ARM64 peripheral inputs with scripts/stage-jason-peripherals.py)
endif
# Explicit inputs, not a wildcard that silently omits a missing library.
# Keep this set equal to stock-20.2.25.json; the host test compares them.
JASON_PERIPHERAL_LIBS := \
    liblog.so libselinux.so libcutils.so libcrypto.so libz.so \
    libc.so libm.so libdl.so libc++.so libutils.so libjson.so \
    libqmi_cci.so libqmi_common_so.so libqmi_encdec.so libqmi_csi.so \
    libbinder.so libmdmdetect.so libperipheral_client.so libqsocket.so \
    libqrtr.so libnl.so libcld80211.so libqmiservices.so libpcre2.so \
    libpackagelistparser.so ld-android.so libvndksupport.so \
    libqmi_client_qmux.so libbase.so libutilscallstack.so libidl.so \
    libdiag.so libdsutils.so libbacktrace.so libunwind.so \
    libunwindstack.so libdexfile.so liblzma.so
JASON_PERIPHERAL_BINS := linker64 pd-mapper pm-service pm-proxy rmt_storage tftp_server cnss-daemon irsc_util
JASON_PERIPHERAL_INPUTS := \
    $(addprefix $(JASON_PERIPHERAL_DIR)/root/lib64/,$(JASON_PERIPHERAL_LIBS)) \
    $(addprefix $(JASON_PERIPHERAL_DIR)/root/bin/,$(JASON_PERIPHERAL_BINS)) \
    $(JASON_PERIPHERAL_DIR)/root/etc/sec_config
ifneq ($(words $(wildcard $(JASON_PERIPHERAL_INPUTS))),$(words $(JASON_PERIPHERAL_INPUTS)))
$(error Incomplete Jason peripheral runtime; verify/re-stage all pinned inputs)
endif
PRODUCT_PACKAGES += jason-vndservicemanager jason-peripheral-check jason-logd-bridge jason-cnss-launch jason-pm-launch
PRODUCT_PACKAGES += jason-radio-probe
PRODUCT_COPY_FILES += \
    $(JASON_PERIPHERAL_DIR)/manifest.json:system/etc/jason/peripheral-manifest.json \
    vendor/xiaomi/jason/init.jason.peripherals.rc:root/init.jason.peripherals.rc \
    vendor/xiaomi/jason/peripherals/launch.sh:system/etc/jason/peripheral-launch.sh \
    vendor/xiaomi/jason/peripherals/supervisor.sh:system/etc/jason/peripheral-supervisor.sh \
    vendor/xiaomi/jason/peripherals/radio-version.sh:system/etc/jason/radio-version.sh \
    vendor/xiaomi/jason/peripherals/rfs-layout.tsv:system/etc/jason/rfs-layout.tsv \
    vendor/xiaomi/jason/peripherals/mountpoint:system/vendor/rfs/.jason-mountpoint \
    vendor/xiaomi/jason/peripherals/mountpoint:system/vendor/firmware/image/.jason-mountpoint \
    $(JASON_PERIPHERAL_DIR)/root/etc/sec_config:system/etc/jason/sec_config \
    $(JASON_PERIPHERAL_DIR)/root/bin/linker64:system/bin/linker64 \
    $(foreach f,pd-mapper pm-service pm-proxy rmt_storage tftp_server cnss-daemon irsc_util,$(JASON_PERIPHERAL_DIR)/root/bin/$(f):system/bin/jason-peripherals/$(f)) \
    $(foreach f,$(JASON_PERIPHERAL_LIBS),$(JASON_PERIPHERAL_DIR)/root/lib64/$(f):system/jason-peripherals/lib64/$(f))
