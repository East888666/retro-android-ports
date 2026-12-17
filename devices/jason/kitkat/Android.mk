# Module-only builds work without installing/starting graphics in the product.
JASON_GRAPHICS_PATH := $(call my-dir)
ifeq ($(TARGET_DEVICE),jason)
include $(JASON_GRAPHICS_PATH)/hyb/Android.mk
include $(JASON_GRAPHICS_PATH)/camera/proxy/Android.mk
include $(JASON_GRAPHICS_PATH)/camera/legacy/Android.mk
include $(JASON_GRAPHICS_PATH)/egl/Android.mk
include $(JASON_GRAPHICS_PATH)/gralloc/Android.mk
include $(JASON_GRAPHICS_PATH)/lights/Android.mk
include $(JASON_GRAPHICS_PATH)/audio/Android.mk
include $(JASON_GRAPHICS_PATH)/time/Android.mk
include $(JASON_GRAPHICS_PATH)/fbtest/Android.mk
include $(JASON_GRAPHICS_PATH)/egltest/Android.mk
include $(JASON_GRAPHICS_PATH)/bindertest/Android.mk
include $(JASON_GRAPHICS_PATH)/bqtest/Android.mk
include $(JASON_GRAPHICS_PATH)/sftest/Android.mk
include $(JASON_GRAPHICS_PATH)/frameworktest/Android.mk
include $(JASON_GRAPHICS_PATH)/netdtest/Android.mk
include $(JASON_GRAPHICS_PATH)/voldtest/Android.mk
include $(JASON_GRAPHICS_PATH)/bootdisplay/Android.mk
include $(JASON_GRAPHICS_PATH)/peripherals/Android.mk
include $(JASON_GRAPHICS_PATH)/radio/Android.mk
# findleaves stops at this Android.mk; nested prebuilts need an explicit include.
include $(JASON_GRAPHICS_PATH)/radio/donor/Android.mk
include $(JASON_GRAPHICS_PATH)/bluetooth/libbt-vendor/Android.mk
endif
