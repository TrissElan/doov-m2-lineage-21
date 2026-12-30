# LineageOS 21.0 for DOOV M2

[![License: MITNC-1.1](https://img.shields.io/badge/License-MITNC--1.1-red.svg)](LICENSE)

Dedicated device tree, vendor extraction recipes, open-source Linux 4.19.191 kernel overlay, AOSP/LineageOS source patches, and flashable firmware utilities for **DOOV M2** (MediaTek `MT6762V/CB` / `mt6765` Helio P22, 6 GB RAM, 128 GB eMMC, `480x960` 60 Hz IPS In-Cell `AXS15260`, PowerVR Rogue GE8320, `MT6357` PMIC/gauge, `PSC5415E` charger, `SGM7220` Type-C CC, Microtrust/Beanpod TEE v400) running **LineageOS 21.0 (Android 14)**.

## Highlights

- **Open-Source Linux 4.19.191 Kernel (`4.19.191-doov_m2`)**: Built cleanly from `KrutosVIP/generic_kernel_mediatek_alps` + `rsuntkOrgs/mtk_connectivity_module` (`staging-4.19`, built-in `wmt`, `wlan_drv_gen4m`, `bt_drv_connac1x`, `gps`, `fm`) + self-contained `kernel_overlay/`:
  - `AXS15260` panel, `axs_ts` touch, `PSC5415E` switching charger, `SGM7220` Type-C CC controller, dual cameras (`IMX376` + `DW9714AF` rear / `OV5670` front), `GPIO178` rear LED flash/torch, and DOOV M2's 2-in-1 single-wire `GPIO159` earpiece/speaker amplifier (`mode=6` receiver / `mode=1` speaker).
  - Accurate **`2180 mAh` fuel-gauge profile & reporting**: Stock `battery0_profile_t0..t4` OCV tables aligned with `g_Q_MAX = 2180 mAh`, `mtk_battery.c` `POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN` unit fix (`2180 mAh / 100%`), and matching `power_profile.xml`.
  - Clean offline charging (KPOC) LCD + PWM backlight power-off and Power-key wake, immediate BC1.1 detection (`mt6357-charger-type`), NOIRQ TOPRGU watchdog suspend/resume (`mtk_wdt` preserving `WDOG_HW_RUNNING`), and stock `wlan_assistant` Wi-Fi NVRAM init (0 DVFSRC WDT resets).
- **Security, Encryption & Build Variant (`userdebug` + `release-keys`)**:
  - `SELinux Enforcing`, File-Based Encryption (`FBE` + `inlinecrypt` metadata encryption), Beanpod Keymaster 4.1 / Gatekeeper, AVB `--flags 3` release-key chain, and `ro.adb.secure=1` (USB debugging off by default).
  - Uses standard LineageOS `userdebug` + `release-keys` so Lineage Recovery retains `permissive recovery;` and allows optional third-party sideload packages (such as GApps) without permission failures.
- **Full Hardware Support**:
  - **VoLTE / Voice / SMS / MMS**: Integrated `com.mediatek.ims` (`IMtkRadioEx@3.0`) with MediaTek `DSBP` carrier switching, bidirectional call recording (`DialerResM2`), and AOSP Contacts duplicate `DEVICE` account fix.
  - **Dual Cameras, Video & Flash**: Rear `IMX376` (AF + LED flash/torch QS tile) and front `OV5670` photo/video recording; official OSS `libstagefright_foundation-v33` shim linked ahead of `libcodec2_vndk.so` for 0.0% idle Codec2 CPU.
  - **100% OSS Accelerometer SubHAL**: Lightweight AOSP `android.hardware.sensors@2.0-service.multihal` SubHAL (`SensorsSubHal.cpp`) replacing proprietary sensor blobs.
- **Compact `480x960` UI Refinements**:
  - 4-step Display Size slider (`180 / 200 / 220 / 240 dpi`) plus direct **Manual DPI** input (`180–240 dpi`) under **Settings -> Display -> Display size and text**.
  - Compact `44 dp` navigation bar, tuned Quick Settings tiles (`64 dp` height, `8 dp` vertical spacing), lockscreen lock icon hidden (`config_show_lock_icon=false`), readable `hdpi` Lineage Recovery with an explicit `Back` entry in submenus, and custom black-background `480x960` LineageOS boot logo (`logo.img`).

## Repository Structure

Pure-source layout (proprietary vendor blobs and third-party tools are not bundled in Git):

- `device/doov/m2/`: Device configuration, `BoardConfig.mk`, `device.mk`, `lineage_m2.mk`, `proprietary-files.txt`, `extract-files.sh`, `setup-makefiles.sh`, OSS HALs (`hal/`, `shims/`), `rootdir/`, `configs/`, `overlay/`, `rro_overlays/`, and `sepolicy/`.
- `kernel_overlay/`: Self-contained Linux 4.19.191 kernel overlay, `patches/0001-doov-m2-oss-kernel.patch`, `m2.dts`, `doov_m2_defconfig`, and `apply_kernel_overlay.sh`.
- `patches/`: 5 clean `git diff` patches (`01`–`05`) for `lineage-21.0` (`patches/README.md`).
- `apply_patches.sh`: Applies all 5 patches idempotently to a `lineage-21.0` tree.
- `flashable/`: Recovery A->B firmware mirror (`copy-partitions`) and stock firmware flasher scripts.
- `logo/`: `480x960` LineageOS `logo.img` builder (`build_doov_m2_logo.py`).

## Release Assets

| File | Required | Description |
| :--- | :--- | :--- |
| `lineage-21.0-*-UNOFFICIAL-m2-signed.zip` | **Yes** | Release-key signed A/B LineageOS 21.0 OTA package (`userdebug`, `release-keys`) |
| `boot.img` | **Yes (First install)** | OSS `4.19.191` kernel + DTB + Lineage Recovery (Boot-as-Recovery) |
| `dtbo.img` | **Yes (First install)** | DOOV M2 device tree overlay (`AXS15260`, `axs_ts`, `mtk_gauge` `2180 mAh`, `gpio_init_default`) |
| `vbmeta.img`, `vbmeta_system.img`, `vbmeta_vendor.img` | **Yes (First install)** | Release-key signed AVB metadata (`vbmeta.img` built with `--flags 3`) |
| `copy-partitions-doov-m2-signed.zip` | **Yes (First install on stock)** | Mirrors active slot's 7 low-level firmware partitions (`lk`, `tee`, `gz`, `scp`, `sspm`, `spmfw`, `md1img`) to inactive slot with SHA-256 verification |
| `doov-m2-firmware-20251217-signed.zip` | Optional | Stock DOOV M2 (`R6203E_128+6_EN_V1.0_20251217`) 7-partition common firmware flasher for inactive slot |
| `logo.img` | Optional | Custom `480x960` black-background LineageOS boot logo |
| `preloader_boot1.bin` | Unlock / Backup / Unbrick | Stock DOOV M2 eMMC `boot1` preloader (`4 MiB`) for upstream `mtkclient` BROM unlock and recovery |
| `SHA256SUMS.txt` | Verification | SHA-256 checksums for all release artifacts |

## Critical Notes Before Flashing

1. **Factory Slot B Low-Level Firmware Is Empty (`0x00`) — `copy-partitions` Mandatory Once**:
   - Factory DOOV M2 units ship with Slot B low-level firmware (`lk_b`, `tee_b`, `gz_b`, `scp_b`, `sspm_b`, `spmfw_b`, `md1img_b`) zero-filled. Standard A/B OTA zips do not include these partitions.
   - On first installation from Slot A Lineage Recovery, sideload `copy-partitions-doov-m2-signed.zip` once and reboot to recovery before sideloading LineageOS.
2. **Bootloader Unlock (`mtkclient` BROM Required) & Hardware Keys**:
   - On DOOV M2, hardware button inputs (`Volume Up/Down`) do not register in bootloader mode (`fastboot flashing unlock` confirmation cannot be accepted, and `Power + Volume` combos do not open the LK boot menu).
   - Enable **OEM unlocking** in Developer Options first, then unlock in BROM mode using upstream [`mtkclient`](https://github.com/bkerler/mtkclient) and `preloader_boot1.bin` from Releases. Always place `--preloader=preloader_boot1.bin` **after** the `mtk.py` subcommand (`e`, `da`, `reset`), and run one command at a time.
   - Use `adb reboot bootloader` and `adb reboot recovery` to enter bootloader and recovery.
3. **Never Relock the Bootloader or Touch Unique Partitions**:
   - Stock `lk` does not support custom AVB keys (`avb_custom_key`). Keep the bootloader unlocked (`ro.boot.flash.locked=0`).
   - Never erase or overwrite low-level/unique partitions (`preloader`, `lk`, `tee`, `gz`, `scp`, `sspm`, `spmfw`, `md1img`, `seccfg`, `sec1`, `otp`, `nvram`, `nvdata`, `nvcfg`, `persist`, `proinfo`, `protect1`, `protect2`, `frp`, `para`).
4. **Clean-Install Order (Virtual A/B)**:
   - Run **Factory reset -> Format data/factory reset** **before** `adb sideload` of the LineageOS OTA zip, then select **Reboot system now** without formatting again.

## First-Time Installation Guide

> Back up your device-unique partitions (`nvram`, `nvdata`, `nvcfg`, `persist`, `proinfo`, `protect1`, `protect2`, `seccfg`, `sec1`, `para`) via `mtkclient` before unlocking or flashing.

1. Verify checksums:
   ```bash
   sha256sum -c SHA256SUMS.txt
   ```
2. Unlock bootloader in BROM mode (power off, hold **Volume Up + Volume Down**, connect USB) using upstream `mtkclient` and `preloader_boot1.bin` from Releases:
   ```bash
   python mtk.py e md_udc,userdata --preloader=preloader_boot1.bin
   python mtk.py da seccfg unlock --preloader=preloader_boot1.bin
   python mtk.py reset --preloader=preloader_boot1.bin
   ```
3. Boot to Android, enable **USB debugging**, reboot to bootloader (`adb reboot bootloader`), flash initial partitions + Lineage Recovery (`boot.img`), and reboot to recovery:
   ```bash
   fastboot flash vbmeta vbmeta.img
   fastboot flash vbmeta_system vbmeta_system.img
   fastboot flash vbmeta_vendor vbmeta_vendor.img
   fastboot flash dtbo dtbo.img
   fastboot flash boot boot.img
   fastboot reboot recovery
   ```
   *(Optional: `fastboot flash logo logo.img` for the LineageOS boot splash.)*
4. *(First-time A/B setup)* In Lineage Recovery on Slot A, select **Apply update -> Apply from ADB** and sideload `copy-partitions-doov-m2-signed.zip`:
   ```bash
   adb sideload copy-partitions-doov-m2-signed.zip
   ```
   Confirm all 7 partitions verify, then select **Advanced -> Reboot to recovery**.
5. Select **Factory reset -> Format data/factory reset**, then **Apply update -> Apply from ADB** and sideload the signed LineageOS 21.0 OTA zip:
   ```bash
   adb sideload lineage-21.0-*-UNOFFICIAL-m2-signed.zip
   ```
6. *(Optional GApps)* Reboot to recovery (**Advanced -> Reboot to recovery**) so the newly flashed slot becomes active before sideloading an Android 14 ARM64 GApps package, then select **Reboot system now**.

## Upgrading an Existing Build

1. Reboot into Lineage Recovery (`adb reboot recovery`).
2. Select **Apply update -> Apply from ADB** and sideload the newer signed OTA zip.
3. Select **Reboot system now** (no factory reset required when upgrading between builds signed with the same release keys).

## Building from Source

1. Sync `lineage-21.0` along with `device/mediatek/sepolicy_vndr` (`lineage-21`) and `hardware/mediatek` (`lineage-21`).
2. Copy `device/doov/m2` into `<lineage_root>/device/doov/m2`.
3. Reconstruct `kernel/doov/m2` and apply source patches:
   ```bash
   ./kernel_overlay/apply_kernel_overlay.sh <lineage_root>
   ./apply_patches.sh <lineage_root>
   ```
4. Extract proprietary vendor blobs from an unpacked stock DOOV M2 vendor dump using `device/doov/m2/extract-files.sh`.
5. Build and sign with your release keys:
   ```bash
   source build/envsetup.sh
   lunch lineage_m2-ap2a-userdebug
   m target-files-package otatools
   ```
   Sign with `sign_target_files_apks` and generate OTA/images with `ota_from_target_files` / `img_from_target_files`.

## License

- **Original Work (`MITNC-1.1`)**: Original device configurations, OSS SubHALs, scripts, and documentation are licensed under [`MITNC-1.1`](LICENSE).
- **Upstream Components**: Kernel sources/patches remain under GPLv2; AOSP/LineageOS patches remain under their respective original licenses.

## Support

If this project is helpful, you can support it via [PayPal](https://www.paypal.com/cgi-bin/webscr?cmd=_s-xclick&hosted_button_id=WFXTNDJ3LYB2U).
