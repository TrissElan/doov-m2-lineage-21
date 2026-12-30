# LineageOS 21.0 Source Patches for DOOV M2

Apply all patches idempotently to a synced `lineage-21.0` source tree:

```bash
./apply_patches.sh <lineage-21.0-root>
```

| Patch | Target Repository | Purpose |
| :--- | :--- | :--- |
| `01_packages-apps-Contacts_m2-dedup-null-local-account.patch` | `packages/apps/Contacts` | Deduplicate local `DEVICE` account entries in the navigation drawer |
| `02_packages-apps-Settings_m2-manual-dpi.patch` | `packages/apps/Settings` | 4-step Display Size slider (`180 / 200 / 220 / 240 dpi`) + manual DPI input |
| `03_frameworks-base_m2-config-show-lock-icon.patch` | `frameworks/base` | Support hiding the lockscreen lock icon via overlay config |
| `04_bootable-recovery_m2-submenu-back-item.patch` | `bootable/recovery` | Explicit Back entry and compact readability in Lineage Recovery submenus |
| `05_frameworks-base_m2-allow-microg-spoof-on-user.patch` | `frameworks/base` | Keep restricted microG signature spoofing functional regardless of build variant |
