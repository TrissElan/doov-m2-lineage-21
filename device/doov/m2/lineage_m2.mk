$(call inherit-product, $(SRC_TARGET_DIR)/product/core_64_bit.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/full_base_telephony.mk)
$(call inherit-product, device/doov/m2/device.mk)
$(call inherit-product, vendor/lineage/config/common_full_phone.mk)

PRODUCT_NAME := lineage_m2
PRODUCT_DEVICE := m2
PRODUCT_BRAND := DOOV
PRODUCT_MANUFACTURER := DOOV
PRODUCT_MODEL := M2

TARGET_BOOT_ANIMATION_RES := 480
