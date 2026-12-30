#!/usr/bin/env bash
set -euo pipefail

if [ "$#" -lt 1 ]; then
    echo "Usage: $0 <lineage-21.0-root>"
    exit 1
fi

TOP="$(cd "$1" && pwd)"
REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PATCH_DIR="$REPO_DIR/patches"

apply_patch() {
    local target_rel="$1"
    local patch_file="$2"
    local target="$TOP/$target_rel"

    if [ ! -d "$target" ]; then
        echo "ERROR: target directory not found: $target"
        exit 1
    fi
    if git -C "$target" apply --reverse --check "$patch_file" 2>/dev/null; then
        echo "SKIP (already applied): $(basename "$patch_file") -> $target_rel"
        return 0
    fi
    echo "APPLY: $(basename "$patch_file") -> $target_rel"
    git -C "$target" apply --check "$patch_file"
    git -C "$target" apply "$patch_file"
}

apply_patch "packages/apps/Contacts" "$PATCH_DIR/01_packages-apps-Contacts_m2-dedup-null-local-account.patch"
apply_patch "packages/apps/Settings" "$PATCH_DIR/02_packages-apps-Settings_m2-manual-dpi.patch"
apply_patch "frameworks/base"        "$PATCH_DIR/03_frameworks-base_m2-config-show-lock-icon.patch"
apply_patch "bootable/recovery"      "$PATCH_DIR/04_bootable-recovery_m2-submenu-back-item.patch"
apply_patch "frameworks/base"        "$PATCH_DIR/05_frameworks-base_m2-allow-microg-spoof-on-user.patch"

echo "All 5 AOSP/LineageOS patches applied cleanly."
