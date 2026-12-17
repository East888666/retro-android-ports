# ARM64 companion is prepared separately; KitKat itself remains ARM32.
JASON_HOME_ENABLED ?= true
ifeq ($(JASON_HOME_ENABLED),true)
JASON_HOME_DIR := vendor/xiaomi/jason-home
ifeq ($(wildcard $(JASON_HOME_DIR)/manifest.json),)
$(error Prepare navigation with scripts/stage-jason-home.py -- see Jason Home guide)
endif
JASON_HOME_LIBS := libQSEEComAPI.so libgf_ca.so libgf_hal.so libhidlbase.so libhidltransport.so libhwbinder.so libpowermanager.so libqti-perfd-client.so vendor.qti.hardware.perf@1.0.so
JASON_HOME_INPUTS := $(JASON_HOME_DIR)/bin/jason-goodix-home64 $(addprefix $(JASON_HOME_DIR)/lib64/,$(JASON_HOME_LIBS))
ifneq ($(words $(wildcard $(JASON_HOME_INPUTS))),$(words $(JASON_HOME_INPUTS)))
$(error Incomplete Jason Home companion; re-run scripts/stage-jason-home.py)
endif
PRODUCT_COPY_FILES += \
    $(JASON_HOME_DIR)/bin/jason-goodix-home64:system/bin/jason-goodix-home64 \
    $(JASON_HOME_DIR)/manifest.json:system/etc/jason/home-manifest.json \
    $(foreach f,$(JASON_HOME_LIBS),$(JASON_HOME_DIR)/lib64/$(f):system/jason-home/lib64/$(f)) \
    vendor/xiaomi/jason/home/init.rc:root/init.jason.home.rc \
    vendor/xiaomi/jason/home/launch.sh:system/etc/jason/home-launch.sh
else ifeq ($(JASON_HOME_ENABLED),false)
PRODUCT_COPY_FILES += vendor/xiaomi/jason/home/init.disabled.rc:root/init.jason.home.rc
else
$(error JASON_HOME_ENABLED must be true or false)
endif
