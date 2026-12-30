#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
set -e

DEVICE=m2
VENDOR=doov
TARGET_ENABLE_CHECKELF=true
MY_DIR="$(cd "$(dirname "$0")" && pwd)"
ANDROID_ROOT="$(cd "$MY_DIR/../../.." && pwd)"
HELPER="$ANDROID_ROOT/tools/extract-utils/extract_utils.sh"
[[ -f "$HELPER" ]] || { echo "Missing $HELPER" >&2; exit 1; }
source "$HELPER"
setup_vendor "$DEVICE" "$VENDOR" "$ANDROID_ROOT" false
function vendor_imports() {
    printf '        "device/doov/m2",\n        "hardware/mediatek",\n        "hardware/mediatek/libmtkperf_client",\n' >> "$1"
}

write_headers "$DEVICE"

# device.mk handles raw CCU data and gates the stock modules by kernel mode.
LIST="$EXTRACT_TMP_DIR/m2-userspace.txt"
grep -Ev '^vendor/(lib/modules/.*\.ko|bin/lib3a\.ccu\.[dp]m)$' "$MY_DIR/proprietary-files.txt" > "$LIST"
write_makefiles "$LIST"
write_footers

# Break the PowerVR Rogue libPVRMtkutils <-> libsrv_um Soong dependency cycle
# while keeping both binaries untouched at runtime.
python3 - "$ANDROID_ROOT/vendor/$VENDOR/$DEVICE/Android.bp" << 'PYEOF'
import re, sys
p = sys.argv[1]
txt = open(p, encoding='utf-8').read()
def fix_block(m):
    blk = m.group(0)
    blk = re.sub(r'"libsrv_um",\s*', '', blk)
    if 'check_elf_files:' not in blk:
        blk = re.sub(r'(\n\s*soc_specific:\s*true,)', r'\n\tcheck_elf_files: false,\1', blk, count=1)
    return blk
new_txt, n = re.subn(r'cc_prebuilt_library_shared \{\n\tname: "libPVRMtkutils",.*?\n\}', fix_block, txt, flags=re.S)
assert n == 1, f"expected 1 libPVRMtkutils block, got {n}"
open(p, 'w', encoding='utf-8', newline='\n').write(new_txt)
PYEOF
