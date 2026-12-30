#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
set -e

DEVICE=m2
VENDOR=doov
TARGET_ENABLE_CHECKELF=true
MY_DIR="$(cd "$(dirname "$0")" && pwd)"
ANDROID_ROOT="$(cd "$MY_DIR/../../.." && pwd)"
HELPER="$ANDROID_ROOT/tools/extract-utils/extract_utils.sh"
if [[ ! -f "$HELPER" ]]; then
    echo "Missing LineageOS 21 extract-utils at $HELPER" >&2
    exit 1
fi

# Only accept an unpacked local image, with vendor/ at the top level.
CLEAN_VENDOR=true
SECTION=
KANG=
while [[ $# -gt 0 ]]; do
    case "$1" in
        -n|--no-cleanup) CLEAN_VENDOR=false ;;
        -k|--kang) KANG=--kang ;;
        -s|--section) SECTION="${2:?Missing section}"; CLEAN_VENDOR=false; shift ;;
        -*) echo "Unknown flag $1" >&2; exit 2 ;;
        *) SRC="$1" ;;
    esac
    shift
done
if [[ -z "$SRC" || ! -f "$SRC/vendor/build.prop" ]]; then
    echo "Usage: $0 [-n] [-k] [-s section] /path/to/unpacked-dump" >&2
    exit 2
fi
SRC="$(cd "$SRC" && pwd)"
source "$HELPER"
setup_vendor "$DEVICE" "$VENDOR" "$ANDROID_ROOT" false "$CLEAN_VENDOR"

function blob_fixup() {
    case "$1" in
        vendor/lib64/libwifi-hal-mtk.so)
            "$PATCHELF" --set-soname libwifi-hal-mtk.so "$2"
            ;;
        # NOTE: lib3a.flash.so and libteei_daemon_vfs.so lack PT_PHDR in stock ELFs.
        # Do NOT run patchelf on them (patchelf 0.14.3 corrupts PHDR layout for Bionic).
        vendor/lib64/libmnl.so)
            "$PATCHELF" --add-needed libcutils.so "$2"
            ;;
        vendor/lib/hw/android.hardware.graphics.mapper@4.0-impl-mediatek.so|vendor/lib64/hw/android.hardware.graphics.mapper@4.0-impl-mediatek.so)
            "$PATCHELF" --set-soname android.hardware.graphics.mapper@4.0-impl-mediatek.so "$2"
            ;;
        vendor/lib/libspeech_enh_lib.so|vendor/lib64/libspeech_enh_lib.so)
            "$PATCHELF" --set-soname libspeech_enh_lib.so "$2"
            ;;
        vendor/lib/hw/vulkan.mt6765.so|vendor/lib64/hw/vulkan.mt6765.so)
            "$PATCHELF" --set-soname vulkan.mt6765.so "$2"
            ;;
        vendor/bin/hw/android.hardware.gnss-service.mediatek|vendor/lib64/hw/android.hardware.gnss-impl-mediatek.so)
            "$PATCHELF" --replace-needed android.hardware.gnss-V1-ndk_platform.so android.hardware.gnss-V1-ndk.so "$2"
            ;;
        vendor/etc/init/init.volte_md_status.rc)
            sed -i 's|/system/vendor/bin/volte_md_status|/vendor/bin/volte_md_status|g' "$2"
            ;;
        vendor/etc/init/android.hardware.drm@1.4-service.widevine.rc)
            # No legacy system-side migration helper on a fresh installation.
            sed -i '/^    start vendor\.move_data_sh$/d; /^service vendor\.move_data_sh /,/^$/d' "$2"
            ;;
        vendor/etc/init/mtkrild.rc)
            sed -i '/socket rild-atci /d' "$2"
            ;;
        vendor/etc/init/microtrust.rc)
            sed -i 's|chmod 0666 /dev/isee_tee0|chmod 0660 /dev/isee_tee0|' "$2"
            ;;
        vendor/bin/hw/camerahalserver|vendor/lib64/libmtkcam_device3_app.so|vendor/lib64/libmtkcam_device3_hal.so|vendor/lib64/libmtkcam_device3_utils.so|vendor/lib64/libmtkcam_hwutils.so|vendor/lib64/libcam.iopipe.so|vendor/lib64/libcam.utils.sensorprovider.so)
            "$PATCHELF" --add-needed libshim_refbase_m2.so "$2"
            ;;
        vendor/lib/*.so|vendor/lib64/*.so|vendor/bin/*) ;;
        *) return 1 ;;
    esac

    # Some HALs also require the specific changes above.
    case "$1" in
        vendor/lib/*.so|vendor/lib64/*.so|vendor/bin/*)
            # CCU firmware in bin/ is not ELF.
            [[ "$1" == vendor/bin/lib3a.ccu.* ]] && return 0
            local needed
            needed=$("$PATCHELF" --print-needed "$2") || return 1
            if grep -Fxq 'libhidltransport.so' <<< "$needed"; then
                "$PATCHELF" --replace-needed libhidltransport.so libhidlbase.so "$2" || return 1
            fi
            if grep -Fxq 'libhwbinder.so' <<< "$needed"; then
                "$PATCHELF" --replace-needed libhwbinder.so libhidlbase.so "$2" || return 1
            fi
            ;;
    esac
}

extract "$MY_DIR/proprietary-files.txt" "$SRC" "$KANG" --section "$SECTION"
bash "$MY_DIR/setup-makefiles.sh"
