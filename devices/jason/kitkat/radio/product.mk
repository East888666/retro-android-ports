# full_jason enables the project modem bridge; call/IMS/data support remains
# experimental and must not be reported as successful from this build option.
JASON_RADIO_QMI ?= true
JASON_IMS_DONOR ?= true
# A default donor build enables QMID and the DPL/RTP bearer client, while keeping
# the framework IMS APN separate from Jason's single RIL-owned bearer.
# Derived defaults turn off RTPD when QMID or the DATAD adapter is disabled.
JASON_IMS_QMID ?= $(JASON_IMS_DONOR)
JASON_IMS_FRAMEWORK_BEARER ?= false
JASON_IMS_DATAD ?= $(JASON_IMS_DONOR)
JASON_IMS_RTPD ?= $(if $(and $(filter true,$(JASON_IMS_QMID)),$(filter true,$(JASON_IMS_DATAD))),true,false)
JASON_IMS_RTPD_DPL_CONFIG_MODE0 ?= false
ifneq ($(words $(JASON_IMS_DONOR)),1)
$(error JASON_IMS_DONOR must be true or false)
endif
ifeq ($(filter true false,$(JASON_IMS_DONOR)),)
$(error JASON_IMS_DONOR must be true or false)
endif
ifeq ($(JASON_IMS_DONOR),true)
ifneq ($(JASON_RADIO_QMI),true)
$(error JASON_IMS_DONOR=true requires JASON_RADIO_QMI=true)
endif
PRODUCT_PROPERTY_OVERRIDES += ro.jason.ims.donor=true
PRODUCT_DEFAULT_PROPERTY_OVERRIDES += ro.jason.ims.donor=true
else
# Keep an intentional opt-out visible in both early and late property files.
PRODUCT_PROPERTY_OVERRIDES += ro.jason.ims.donor=false
PRODUCT_DEFAULT_PROPERTY_OVERRIDES += ro.jason.ims.donor=false
endif
ifneq ($(words $(JASON_IMS_QMID)),1)
$(error JASON_IMS_QMID must be true or false)
endif
ifeq ($(filter true false,$(JASON_IMS_QMID)),)
$(error JASON_IMS_QMID must be true or false)
endif
ifeq ($(JASON_IMS_QMID),true)
ifneq ($(JASON_IMS_DONOR),true)
$(error JASON_IMS_QMID=true requires JASON_IMS_DONOR=true)
endif
PRODUCT_PROPERTY_OVERRIDES += ro.jason.ims.qmid=true
PRODUCT_DEFAULT_PROPERTY_OVERRIDES += ro.jason.ims.qmid=true
PRODUCT_PACKAGES += jason-qmuxd
else
PRODUCT_PROPERTY_OVERRIDES += ro.jason.ims.qmid=false
PRODUCT_DEFAULT_PROPERTY_OVERRIDES += ro.jason.ims.qmid=false
endif
ifneq ($(words $(JASON_IMS_FRAMEWORK_BEARER)),1)
$(error JASON_IMS_FRAMEWORK_BEARER must be true or false)
endif
ifeq ($(filter true false,$(JASON_IMS_FRAMEWORK_BEARER)),)
$(error JASON_IMS_FRAMEWORK_BEARER must be true or false)
endif
ifeq ($(JASON_IMS_FRAMEWORK_BEARER),true)
ifneq ($(JASON_IMS_DONOR),true)
$(error JASON_IMS_FRAMEWORK_BEARER=true requires JASON_IMS_DONOR=true)
endif
ifneq ($(JASON_IMS_QMID),true)
$(error JASON_IMS_FRAMEWORK_BEARER=true requires JASON_IMS_QMID=true)
endif
PRODUCT_PROPERTY_OVERRIDES += ro.jason.ims.framework_bearer=true
PRODUCT_DEFAULT_PROPERTY_OVERRIDES += ro.jason.ims.framework_bearer=true
else
PRODUCT_PROPERTY_OVERRIDES += ro.jason.ims.framework_bearer=false
PRODUCT_DEFAULT_PROPERTY_OVERRIDES += ro.jason.ims.framework_bearer=false
endif
ifneq ($(words $(JASON_IMS_DATAD)),1)
$(error JASON_IMS_DATAD must be true or false)
endif
ifeq ($(filter true false,$(JASON_IMS_DATAD)),)
$(error JASON_IMS_DATAD must be true or false)
endif
ifeq ($(JASON_IMS_DATAD),true)
ifneq ($(JASON_IMS_DONOR),true)
$(error JASON_IMS_DATAD=true requires JASON_IMS_DONOR=true)
endif
PRODUCT_PROPERTY_OVERRIDES += ro.jason.ims.datad=true
PRODUCT_DEFAULT_PROPERTY_OVERRIDES += ro.jason.ims.datad=true
else
PRODUCT_PROPERTY_OVERRIDES += ro.jason.ims.datad=false
PRODUCT_DEFAULT_PROPERTY_OVERRIDES += ro.jason.ims.datad=false
endif
ifneq ($(words $(JASON_IMS_RTPD_DPL_CONFIG_MODE0)),1)
$(error JASON_IMS_RTPD_DPL_CONFIG_MODE0 must be true or false)
endif
ifeq ($(filter true false,$(JASON_IMS_RTPD_DPL_CONFIG_MODE0)),)
$(error JASON_IMS_RTPD_DPL_CONFIG_MODE0 must be true or false)
endif
ifeq ($(JASON_IMS_RTPD_DPL_CONFIG_MODE0),true)
ifneq ($(JASON_IMS_RTPD),true)
$(error JASON_IMS_RTPD_DPL_CONFIG_MODE0=true requires JASON_IMS_RTPD=true)
endif
endif
ifneq ($(words $(JASON_IMS_RTPD)),1)
$(error JASON_IMS_RTPD must be true or false)
endif
ifeq ($(filter true false,$(JASON_IMS_RTPD)),)
$(error JASON_IMS_RTPD must be true or false)
endif
ifeq ($(JASON_IMS_RTPD),true)
ifneq ($(JASON_IMS_DONOR),true)
$(error JASON_IMS_RTPD=true requires JASON_IMS_DONOR=true)
endif
ifneq ($(JASON_IMS_QMID),true)
$(error JASON_IMS_RTPD=true requires JASON_IMS_QMID=true)
endif
ifneq ($(JASON_IMS_DATAD),true)
$(error JASON_IMS_RTPD=true requires JASON_IMS_DATAD=true)
endif
PRODUCT_PROPERTY_OVERRIDES += ro.jason.ims.rtpd=true
PRODUCT_DEFAULT_PROPERTY_OVERRIDES += ro.jason.ims.rtpd=true
PRODUCT_COPY_FILES += vendor/xiaomi/jason/radio/init.rtpd.rc:root/init.jason.ims-rtpd.rc
else
PRODUCT_PROPERTY_OVERRIDES += ro.jason.ims.rtpd=false
PRODUCT_DEFAULT_PROPERTY_OVERRIDES += ro.jason.ims.rtpd=false
PRODUCT_COPY_FILES += vendor/xiaomi/jason/radio/init.rtpd.disabled.rc:root/init.jason.ims-rtpd.rc
endif
ifeq ($(JASON_RADIO_QMI),true)
# full_base.mk inherits generic_no_telephony.mk, so neither UI is inherited.
# Keep the project RIL; telephony.mk would also add the unrelated stock rild.
PRODUCT_PACKAGES += jason-qmi-ril jason-ims-probe jason-ims-bearer jason-ims-dcm Dialer Mms
# TeleService shows the existing 4G/3G/2G menu only with the QMI RIL.
PRODUCT_PACKAGE_OVERLAYS += vendor/xiaomi/jason/overlay-radio
PRODUCT_PROPERTY_OVERRIDES += ro.radio.noril=false ro.telephony.default_network=9 \
    ro.jason.radio.network_modes=true
PRODUCT_COPY_FILES += \
    vendor/xiaomi/jason/radio/init.rc:root/init.jason.radio.rc \
    vendor/xiaomi/jason/radio/apns-conf.xml:system/etc/apns-conf.xml \
    frameworks/native/data/etc/android.hardware.telephony.gsm.xml:system/etc/permissions/android.hardware.telephony.gsm.xml
ifeq ($(JASON_IMS_DONOR),true)
ifneq ($(words $(wildcard vendor/xiaomi/jason-ims-v5/ims.apk vendor/xiaomi/jason-ims-v5/QComQMIPermissions.apk vendor/xiaomi/jason-ims-v5/imslibrary.jar vendor/xiaomi/jason-ims-v5/ims.xml)),4)
$(error Stage the hash-verified MIUI V5 IMS assets with scripts/stage-jason-miui-ims.py)
endif
PRODUCT_PACKAGES += JasonMiuiIms JasonQComQmiPermissions
PRODUCT_COPY_FILES += \
    vendor/xiaomi/jason-ims-v5/imslibrary.jar:system/framework/imslibrary.jar \
    vendor/xiaomi/jason-ims-v5/ims.xml:system/etc/permissions/ims.xml
ifeq ($(JASON_IMS_QMID),true)
ifneq ($(words $(wildcard vendor/xiaomi/jason-ims-v5/qmi/bin/imsqmidaemon vendor/xiaomi/jason-ims-v5/qmi/lib/libqmiservices.so vendor/xiaomi/jason-ims-v5/qmi/lib/libqmi_cci.so vendor/xiaomi/jason-ims-v5/qmi/lib/libqmi_client_qmux.so vendor/xiaomi/jason-ims-v5/qmi/lib/libqmi_encdec.so vendor/xiaomi/jason-ims-v5/qmi/lib/libqmi.so vendor/xiaomi/jason-ims-v5/qmi/lib/libidl.so vendor/xiaomi/jason-ims-v5/qmi/lib/libdiag.so vendor/xiaomi/jason-ims-v5/qmi/lib/libdsutils.so)),9)
$(error Stage the audited MIUI IMS QMI sidecar with scripts/stage-jason-miui-ims.py --include-qmid)
endif
PRODUCT_COPY_FILES += \
    vendor/xiaomi/jason-ims-v5/qmi/bin/imsqmidaemon:system/bin/imsqmidaemon \
    vendor/xiaomi/jason-ims-v5/qmi/lib/libqmiservices.so:system/lib/libqmiservices.so \
    vendor/xiaomi/jason-ims-v5/qmi/lib/libqmi_cci.so:system/lib/libqmi_cci.so \
    vendor/xiaomi/jason-ims-v5/qmi/lib/libqmi_client_qmux.so:system/lib/libqmi_client_qmux.so \
    vendor/xiaomi/jason-ims-v5/qmi/lib/libqmi_encdec.so:system/lib/libqmi_encdec.so \
    vendor/xiaomi/jason-ims-v5/qmi/lib/libqmi.so:system/lib/libqmi.so \
    vendor/xiaomi/jason-ims-v5/qmi/lib/libidl.so:system/lib/libidl.so \
    vendor/xiaomi/jason-ims-v5/qmi/lib/libdiag.so:system/lib/libdiag.so \
    vendor/xiaomi/jason-ims-v5/qmi/lib/libdsutils.so:system/lib/libdsutils.so
endif
ifeq ($(JASON_IMS_RTPD),true)
ifneq ($(words $(wildcard vendor/xiaomi/jason-ims-v5/rtp/bin/ims_rtp_daemon vendor/xiaomi/jason-ims-v5/rtp/lib/lib-imsdpl.so vendor/xiaomi/jason-ims-v5/rtp/lib/lib-rtpsl.so vendor/xiaomi/jason-ims-v5/rtp/lib/lib-rtpcore.so vendor/xiaomi/jason-ims-v5/rtp/lib/lib-rtpdaemoninterface.so vendor/xiaomi/jason-ims-v5/rtp/lib/lib-rtpcommon.so vendor/xiaomi/jason-ims-v5/rtp/lib/libqmi_csi.so vendor/xiaomi/jason-ims-v5/rtp/lib/lib-dplmedia.so vendor/xiaomi/jason-ims-v5/rtp/lib/libqcci_legacy.so vendor/xiaomi/jason-ims-v5/rtp/lib/libdsi_netctrl.so vendor/xiaomi/jason-ims-v5/rtp/lib/libtime_genoff.so vendor/xiaomi/jason-ims-v5/rtp/lib/libqdi.so vendor/xiaomi/jason-ims-v5/rtp/lib/libnetmgr.so vendor/xiaomi/jason-ims-v5/rtp/lib/libdsnetutils.so vendor/xiaomi/jason-ims-v5/rtp/lib/lib-imsqimf.so vendor/xiaomi/jason-ims-v5/rtp/lib/lib-imsrcs.so vendor/xiaomi/jason-ims-v5/rtp/lib/lib-imsxml.so vendor/xiaomi/jason-ims-v5/rtp/lib/lib-imsSDP.so)),18)
$(error Stage the hash-pinned MIUI IMS RTP/DPL closure with scripts/stage-jason-miui-ims.py --include-rtpd)
endif
JASON_IMS_RTPD_CORE_LIBRARY := vendor/xiaomi/jason-ims-v5/rtp/lib/lib-rtpcore.so
ifeq ($(JASON_IMS_RTPD_DPL_CONFIG_MODE0),true)
ifneq ($(words $(wildcard vendor/xiaomi/jason-ims-v5/rtp/experimental/lib-rtpcore-dpl-config-mode0.so)),1)
$(error Stage the optional mode0 overlay with scripts/stage-jason-miui-ims.py --include-rtpd-dpl-config-mode0-experiment)
endif
JASON_IMS_RTPD_CORE_LIBRARY := vendor/xiaomi/jason-ims-v5/rtp/experimental/lib-rtpcore-dpl-config-mode0.so
endif
PRODUCT_COPY_FILES += \
    vendor/xiaomi/jason-ims-v5/rtp/bin/ims_rtp_daemon:system/bin/ims_rtp_daemon \
    vendor/xiaomi/jason-ims-v5/rtp/lib/lib-imsdpl.so:system/lib/lib-imsdpl.so \
    vendor/xiaomi/jason-ims-v5/rtp/lib/lib-rtpsl.so:system/lib/lib-rtpsl.so \
    $(JASON_IMS_RTPD_CORE_LIBRARY):system/lib/lib-rtpcore.so \
    vendor/xiaomi/jason-ims-v5/rtp/lib/lib-rtpdaemoninterface.so:system/lib/lib-rtpdaemoninterface.so \
    vendor/xiaomi/jason-ims-v5/rtp/lib/lib-rtpcommon.so:system/lib/lib-rtpcommon.so \
    vendor/xiaomi/jason-ims-v5/rtp/lib/libqmi_csi.so:system/lib/libqmi_csi.so \
    vendor/xiaomi/jason-ims-v5/rtp/lib/lib-dplmedia.so:system/lib/lib-dplmedia.so \
    vendor/xiaomi/jason-ims-v5/rtp/lib/libqcci_legacy.so:system/lib/libqcci_legacy.so \
    vendor/xiaomi/jason-ims-v5/rtp/lib/libdsi_netctrl.so:system/lib/libdsi_netctrl.so \
    vendor/xiaomi/jason-ims-v5/rtp/lib/libtime_genoff.so:system/lib/libtime_genoff.so \
    vendor/xiaomi/jason-ims-v5/rtp/lib/libqdi.so:system/lib/libqdi.so \
    vendor/xiaomi/jason-ims-v5/rtp/lib/libnetmgr.so:system/lib/libnetmgr.so \
    vendor/xiaomi/jason-ims-v5/rtp/lib/libdsnetutils.so:system/lib/libdsnetutils.so
PRODUCT_COPY_FILES += \
    vendor/xiaomi/jason-ims-v5/rtp/lib/lib-imsqimf.so:system/vendor/lib/lib-imsqimf.so \
    vendor/xiaomi/jason-ims-v5/rtp/lib/lib-imsrcs.so:system/vendor/lib/lib-imsrcs.so \
    vendor/xiaomi/jason-ims-v5/rtp/lib/lib-imsxml.so:system/vendor/lib/lib-imsxml.so \
    vendor/xiaomi/jason-ims-v5/rtp/lib/lib-imsSDP.so:system/vendor/lib/lib-imsSDP.so
endif
endif
else ifeq ($(JASON_RADIO_QMI),false)
PRODUCT_PROPERTY_OVERRIDES += ro.radio.noril=true
PRODUCT_COPY_FILES += vendor/xiaomi/jason/radio/init.disabled.rc:root/init.jason.radio.rc
else
$(error JASON_RADIO_QMI must be true or false)
endif
