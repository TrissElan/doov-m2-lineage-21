LOCAL_PATH := device/doov/m2
DOOV_USE_OSS_KERNEL ?= true

PRODUCT_SHIPPING_API_LEVEL := 31
PRODUCT_USE_DYNAMIC_PARTITIONS := true
$(call inherit-product, $(SRC_TARGET_DIR)/product/virtual_ab_ota/compression.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/updatable_apex.mk)
$(call inherit-product, frameworks/native/build/phone-xhdpi-4096-dalvik-heap.mk)

PRODUCT_SOONG_NAMESPACES += \
    $(LOCAL_PATH) \
    hardware/google/interfaces \
    hardware/google/pixel \
    hardware/mediatek \
    hardware/mediatek/libmtkperf_client

PRODUCT_AAPT_CONFIG := normal hdpi
PRODUCT_AAPT_PREF_CONFIG := hdpi
PRODUCT_CHARACTERISTICS := phone
DEVICE_PACKAGE_OVERLAYS += $(LOCAL_PATH)/overlay

# Boot control: android.hardware.boot@1.2-impl installs android.hardware.boot@1.0-impl-1.2.so.
PRODUCT_PACKAGES += \
    android.hardware.boot@1.2-impl \
    android.hardware.boot@1.2-impl.recovery \
    android.hardware.boot@1.2-service \
    create_pl_dev \
    create_pl_dev.recovery \
    android.hardware.fastboot@1.1-impl-mock \
    fastbootd \
    update_engine \
    update_engine_sideload \
    update_verifier \
    vndservicemanager

PRODUCT_PACKAGES += \
    android.hardware.health-service.mediatek \
    android.hardware.health-service.mediatek-recovery \
    android.hardware.lights-service.m2 \
    android.hardware.memtrack-service.m2 \
    android.hardware.power-service.pixel-libperfmgr \
    android.hardware.thermal-service.mediatek \
    android.hardware.usb-service.mediatek \
    android.hardware.usb.gadget-service.mediatek \
    android.hardware.vibrator-service.mediatek \
    vendor.mediatek.hardware.mtkpower@1.2-service.stub \
    libmtkperf_client \
    libmtkperf_client_vendor

# Use the AOSP audio host to load Bluetooth Audio AIDL in process.
PRODUCT_PACKAGES += \
    android.hardware.audio.service \
    android.hardware.audio@7.0-impl \
    android.hardware.audio.effect@7.0-impl \
    android.hardware.bluetooth.audio-impl \
    audio.bluetooth.default \
    audio.r_submix.default \
    audio.usb.default \
    libbundlewrapper \
    libdownmix \
    libdynproc \
    libeffectproxy \
    libldnhncr \
    libreverbwrapper \
    libvisualizer

PRODUCT_PACKAGES += \
    android.hardware.wifi-service \
    hostapd \
    libwifi-hal-wrapper \
    wpa_supplicant

PRODUCT_PACKAGES += \
    android.hardware.cas@1.2-service-lazy \
    android.hardware.drm-service.clearkey \
    android.hardware.gatekeeper@1.0-service \
    android.hardware.graphics.composer@2.1-service \
    android.hardware.media.omx@1.0-service \
    android.hardware.sensors@2.0-service.multihal \
    libclearkeycasplugin \
    libprotobuf-cpp-lite-3.9.1-vendorcompat \
    libshim_refbase_m2 \
    libstagefright_foundation-v33 \
    libstagefright_softomx_plugin \
    DialerResM2 \
    ImsService \
    sensors.subhal.m2

# CCU firmware data lives in bin but is not executable ELF.
PRODUCT_COPY_FILES += \
    vendor/doov/m2/proprietary/vendor/bin/lib3a.ccu.dm:$(TARGET_COPY_OUT_VENDOR)/bin/lib3a.ccu.dm \
    vendor/doov/m2/proprietary/vendor/bin/lib3a.ccu.pm:$(TARGET_COPY_OUT_VENDOR)/bin/lib3a.ccu.pm

# Keep the stock module ABI out of source kernel builds.
ifneq ($(DOOV_USE_OSS_KERNEL),true)
M2_STOCK_MODULES := bt_drv_connac1x connfem fmradio_drv_mt6631 fpsgo gps_drv met \
    wlan_drv_gen4m wmt_chrdev_wifi wmt_drv
PRODUCT_COPY_FILES += $(foreach mod,$(M2_STOCK_MODULES),\
    vendor/doov/m2/proprietary/vendor/lib/modules/$(mod).ko:$(TARGET_COPY_OUT_VENDOR)/lib/modules/$(mod).ko)
endif

PRODUCT_COPY_FILES += \
    frameworks/av/services/audiopolicy/config/bluetooth_audio_policy_configuration_7_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/bluetooth_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/default_volume_tables.xml:$(TARGET_COPY_OUT_VENDOR)/etc/default_volume_tables.xml \
    frameworks/av/services/audiopolicy/config/r_submix_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/r_submix_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/usb_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/usb_audio_policy_configuration.xml \
    frameworks/av/media/libstagefright/data/media_codecs_google_video_le.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_google_video_le.xml \
    frameworks/av/media/libstagefright/data/media_codecs_google_audio.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_google_audio.xml \
    $(LOCAL_PATH)/configs/sysconfig/com.mediatek.ims.config.xml:$(TARGET_COPY_OUT_PRODUCT)/etc/sysconfig/com.mediatek.ims.config.xml \
    $(LOCAL_PATH)/configs/permissions/privapp-permissions-com.mediatek.ims.xml:$(TARGET_COPY_OUT_SYSTEM_EXT)/etc/permissions/privapp-permissions-com.mediatek.ims.xml \
    $(LOCAL_PATH)/configs/media/media_profiles_V1_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_profiles_V1_0.xml \
    $(LOCAL_PATH)/rootdir/etc/init.m2.audio.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.m2.audio.rc \
    $(LOCAL_PATH)/configs/permissions/m2.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/m2.xml \
    $(LOCAL_PATH)/configs/audio/audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_configuration.xml \
    $(LOCAL_PATH)/configs/audio/audio_policy_volumes.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_volumes.xml \
    $(LOCAL_PATH)/configs/power/powerhint.json:$(TARGET_COPY_OUT_VENDOR)/etc/powerhint.json \
    $(LOCAL_PATH)/configs/sensors/hals.conf:$(TARGET_COPY_OUT_VENDOR)/etc/sensors/hals.conf \
    $(LOCAL_PATH)/configs/thermal/thermal_info_config.json:$(TARGET_COPY_OUT_VENDOR)/etc/thermal_info_config.json \
    $(LOCAL_PATH)/configs/wifi/wpa_supplicant.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/wpa_supplicant.conf \
    $(LOCAL_PATH)/rootdir/etc/init.doov_m2.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.doov_m2.rc \
    $(LOCAL_PATH)/rootdir/etc/init.m2.usb.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.m2.usb.rc \
    $(LOCAL_PATH)/rootdir/etc/ueventd.rc:$(TARGET_COPY_OUT_VENDOR)/etc/ueventd.rc \
    $(LOCAL_PATH)/rootdir/etc/init.recovery.mt6765.rc:$(TARGET_COPY_OUT_RECOVERY)/root/init.recovery.mt6765.rc \
    $(LOCAL_PATH)/rootdir/etc/init.recovery.mt6765.rc:$(TARGET_COPY_OUT_RECOVERY)/root/init.recovery.mt6762.rc \
    $(LOCAL_PATH)/rootdir/etc/fstab.enableswap:$(TARGET_COPY_OUT_VENDOR)/etc/fstab.enableswap

PRODUCT_COPY_FILES += $(foreach soc,mt6762 mt6765,\
    $(LOCAL_PATH)/rootdir/etc/fstab.$(soc):$(TARGET_COPY_OUT_VENDOR)/etc/fstab.$(soc) \
    $(LOCAL_PATH)/rootdir/etc/fstab.$(soc):$(TARGET_COPY_OUT_RECOVERY)/root/first_stage_ramdisk/fstab.$(soc))

M2_FEATURES := audio.low_latency bluetooth bluetooth_le camera location.gps \
    opengles.aep se.omapi.uicc sensor.accelerometer \
    telephony.gsm telephony.ims touchscreen.multitouch.distinct usb.accessory usb.host \
    wifi wifi.direct wifi.passpoint
PRODUCT_COPY_FILES += $(foreach feature,$(M2_FEATURES),\
    frameworks/native/data/etc/android.hardware.$(feature).xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.$(feature).xml)
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/handheld_core_hardware.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/handheld_core_hardware.xml

$(call inherit-product, vendor/doov/m2/m2-vendor.mk)
