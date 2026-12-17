# Bounded speaker playback is user-confirmed with the ADSP listener;
# cold-boot integration remains pending. False selects the discard fallback.
JASON_AUDIO_SPEAKER ?= true
ifeq ($(JASON_AUDIO_SPEAKER),true)
JASON_AUDIO_DIR := vendor/xiaomi/jason-audio
JASON_AUDIO_LIBS := \
    vendor/lib/libacdbloader.so vendor/lib/libaudcal.so \
    vendor/lib/libacdbrtac.so vendor/lib/libadiertac.so \
    vendor/lib/libacdb-fts.so vendor/lib/libdiag.so \
    system/lib/libutils.so system/lib/libtinyalsa.so \
    system/lib/libc++.so system/lib/libvndksupport.so
JASON_AUDIO_DATA := \
    vendor/etc/acdbdata/adsp_avs_config.acdb \
    vendor/etc/acdbdata/Forte/Forte_Bluetooth_cal.acdb \
    vendor/etc/acdbdata/Forte/Forte_General_cal.acdb \
    vendor/etc/acdbdata/Forte/Forte_Global_cal.acdb \
    vendor/etc/acdbdata/Forte/Forte_Handset_cal.acdb \
    vendor/etc/acdbdata/Forte/Forte_Hdmi_cal.acdb \
    vendor/etc/acdbdata/Forte/Forte_Headset_cal.acdb \
    vendor/etc/acdbdata/Forte/Forte_Speaker_cal.acdb
JASON_AUDIO_XML := vendor/etc/mixer_paths.xml vendor/etc/audio_platform_info.xml
JASON_AUDIO_DSP := bin/adsprpcd lib64/libadsprpc.so lib64/libadsp_default_listener.so \
    vendor/lib/rfsa/adsp/libdirac-capiv2.so vendor/lib/rfsa/adsp/dirac_resource.dar
JASON_AUDIO_INPUTS := $(addprefix $(JASON_AUDIO_DIR)/root/,$(JASON_AUDIO_LIBS) $(JASON_AUDIO_DATA) $(JASON_AUDIO_XML) $(JASON_AUDIO_DSP))
ifeq ($(wildcard $(JASON_AUDIO_DIR)/manifest.json),)
$(error Stage pinned speaker calibration with scripts/stage-jason-audio.py)
endif
ifneq ($(words $(wildcard $(JASON_AUDIO_INPUTS))),$(words $(JASON_AUDIO_INPUTS)))
$(error Incomplete pinned Jason audio closure; verify/re-stage before building)
endif
PRODUCT_PACKAGES += audio.primary.qcom
JASON_AUDIO_POLICY := audio/audio_policy.conf
JASON_AUDIO_INIT := audio/init.speaker.rc
PRODUCT_COPY_FILES += \
    $(foreach f,$(JASON_AUDIO_LIBS),$(JASON_AUDIO_DIR)/root/$(f):$(call jason-donor-lib-dest,$(f))) \
    $(foreach f,$(JASON_AUDIO_DATA),$(JASON_AUDIO_DIR)/root/$(f):system/$(f)) \
    $(JASON_AUDIO_DIR)/root/vendor/etc/mixer_paths.xml:system/etc/jason/audio/mixer_paths.xml \
    $(JASON_AUDIO_DIR)/root/vendor/etc/audio_platform_info.xml:system/etc/jason/audio/audio_platform_info.xml \
    $(JASON_AUDIO_DIR)/manifest.json:system/etc/jason/audio/manifest.json \
    $(JASON_AUDIO_DIR)/root/bin/adsprpcd:system/bin/jason-audio/adsprpcd \
    $(JASON_AUDIO_DIR)/root/lib64/libadsprpc.so:system/jason-audio/lib64/libadsprpc.so \
    $(JASON_AUDIO_DIR)/root/lib64/libadsp_default_listener.so:system/jason-audio/lib64/libadsp_default_listener.so \
    $(JASON_AUDIO_DIR)/root/vendor/lib/rfsa/adsp/libdirac-capiv2.so:system/vendor/lib/rfsa/adsp/libdirac-capiv2.so \
    $(JASON_AUDIO_DIR)/root/vendor/lib/rfsa/adsp/dirac_resource.dar:system/vendor/lib/rfsa/adsp/dirac_resource.dar \
    vendor/xiaomi/jason/audio/adsp-listener.sh:system/etc/jason/audio/adsp-listener.sh \
    vendor/xiaomi/jason/peripherals/mountpoint:system/vendor/dsp/.jason-mountpoint
else ifeq ($(JASON_AUDIO_SPEAKER),false)
PRODUCT_PACKAGES += audio.primary.default
JASON_AUDIO_POLICY := frameworktest/audio_policy.conf
JASON_AUDIO_INIT := audio/init.disabled.rc
else
$(error JASON_AUDIO_SPEAKER must be true or false)
endif
