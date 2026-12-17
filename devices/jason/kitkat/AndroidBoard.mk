LOCAL_PATH := $(call my-dir)

# Extracted, unmodified Image.gz-dtb from the audited target boot, not cancro.
file := $(INSTALLED_KERNEL_TARGET)
ALL_PREBUILT += $(file)
$(file): $(TARGET_PREBUILT_KERNEL) | $(ACP)
	$(transform-prebuilt-to-target)
