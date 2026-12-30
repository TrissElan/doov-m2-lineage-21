#!/usr/bin/env bash
set -euo pipefail

# Reconstructs kernel/doov/m2 cleanly from the upstream Linux 4.19.191 base kernel,
# MediaTek staging-4.19 connectivity module, and this repository's kernel_overlay.

BASE_KERNEL_REPO="https://github.com/KrutosVIP/generic_kernel_mediatek_alps.git"
BASE_KERNEL_COMMIT="3b9234c2fcf611a908e03e984836da0119f5db44"
CONN_MODULE_REPO="https://github.com/rsuntkOrgs/mtk_connectivity_module.git"
CONN_MODULE_BRANCH="staging-4.19"

if [ "$#" -lt 1 ]; then
    echo "Usage: $0 <lineage-21.0-root>"
    exit 1
fi

TOP="$(cd "$1" && pwd)"
OVERLAY_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TARGET="$TOP/kernel/doov/m2"

if [ ! -d "$TARGET/.git" ]; then
    echo "Cloning base Linux 4.19.191 kernel at $BASE_KERNEL_COMMIT..."
    mkdir -p "$TARGET"
    git -C "$TARGET" init -q
    git -C "$TARGET" remote add origin "$BASE_KERNEL_REPO"
    git -C "$TARGET" fetch --depth=1 origin "$BASE_KERNEL_COMMIT"
    git -C "$TARGET" checkout -q FETCH_HEAD
fi

if [ ! -d "$TARGET/drivers/misc/mediatek/connectivity/wlan/core/gen4m" ]; then
    echo "Cloning MediaTek connectivity module ($CONN_MODULE_BRANCH)..."
    TMP_CONN="$(mktemp -d)"
    trap 'rm -rf "$TMP_CONN"' EXIT
    git clone --depth=1 -b "$CONN_MODULE_BRANCH" "$CONN_MODULE_REPO" "$TMP_CONN/conn"
    rm -rf "$TMP_CONN/conn/.git"
    cp -a "$TMP_CONN/conn/." "$TARGET/drivers/misc/mediatek/connectivity/"
    # Restore tracked base-kernel connectivity files before applying 0001 patch.
    git -C "$TARGET" checkout -- drivers/misc/mediatek/connectivity/
fi

PATCH_FILE="$OVERLAY_DIR/patches/0001-doov-m2-oss-kernel.patch"
if git -C "$TARGET" apply --reverse --check "$PATCH_FILE" 2>/dev/null; then
    echo "SKIP (already applied): $(basename "$PATCH_FILE")"
else
    echo "APPLY: $(basename "$PATCH_FILE")"
    git -C "$TARGET" apply --check "$PATCH_FILE"
    git -C "$TARGET" apply "$PATCH_FILE"
fi

echo "Copying kernel_overlay files into $TARGET..."
for sub in arch drivers kernel security; do
    if [ -d "$OVERLAY_DIR/$sub" ]; then
        cp -a "$OVERLAY_DIR/$sub/." "$TARGET/$sub/"
    fi
done

echo "Kernel tree ready at $TARGET (base commit $BASE_KERNEL_COMMIT)."
