#!/usr/bin/env python3
"""Prepare build inputs from a local M2 partition dump, without device access."""
import argparse
import struct
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("dump", type=Path, help="directory containing boot_a.img and dtbo_a.img")
parser.add_argument("--force", action="store_true",
                    help="replace prepared images and remove stale .dtb inputs")
args = parser.parse_args()
dump = args.dump
boot = (dump / "boot_a.img").read_bytes()
dtbo = (dump / "dtbo_a.img").read_bytes()
if len(boot) < 1660:
    parser.error("truncated boot header")
ks, ka, rs, ra, second, _, tags, page, version = struct.unpack_from("<9I", boot, 8)
recovery_size, _, header_size, ds, da = struct.unpack_from("<IQIIQ", boot, 1632)
if header_size != 1660:
    parser.error("expected a 1660-byte v2 header")
if (boot[:8], version, page, ka, ra, tags, da, second, recovery_size) != (
        b"ANDROID!", 2, 2048, 0x40080000, 0x51B00000, 0x47880000, 0x47880000, 0, 0):
    parser.error("unexpected M2 boot layout")
offset = page * (1 + (ks + page - 1) // page + (rs + page - 1) // page)
kernel = boot[page:page + ks]
dtb = boot[offset:offset + ds]
if kernel[:2] != b"\x1f\x8b" or len(dtb) != ds or len(dtbo) != 8388608:
    parser.error("invalid kernel or DT image size")
if len(dtb) < 64:
    parser.error("truncated DTB table")
for table in (dtb, dtbo):
    magic, total, _, _, count, entries = struct.unpack_from(">6I", table)
    if entries < 32 or entries + 32 > len(table):
        parser.error("invalid DT table entry offset")
    size, start = struct.unpack_from(">II", table, entries)
    if (magic != 0xd7b7ab1e or total > len(table) or count != 1 or start + size > total
            or table[start:start + 4] != b"\xd0\x0d\xfe\xed"):
        parser.error("invalid MTK DT table")
# The build will generate a new AVB footer. Drop stock padding and signatures.
dtbo = dtbo[:struct.unpack_from(">I", dtbo, 4)[0]]
root = Path(__file__).resolve().parent / "prebuilt"
dtb_dir = root / "dtb"
images = {root / "Image.gz": kernel, dtb_dir / "mt6765.dtb": dtb, root / "dtbo.img": dtbo}
for folder in (root, dtb_dir):
    if folder.resolve() != folder or folder.is_symlink():
        parser.error(f"unexpected output directory: {folder}")
# The platform concatenates every *.dtb in this directory.
stale = set(dtb_dir.glob("*.dtb")) - images.keys()
for path in stale | images.keys():
    if path.is_symlink() or path.resolve() != path:
        parser.error(f"unexpected output link: {path}")
    if path.exists():
        if not args.force:
            parser.error(f"{path} exists, use --force to refresh inputs")
        if not path.is_file() or path.stat().st_nlink != 1:
            parser.error(f"unsafe output file: {path}")
dtb_dir.mkdir(parents=True, exist_ok=True)
for path, blob in images.items():
    with path.open("wb" if args.force else "xb") as output:
        output.write(blob)
if args.force:
    for path in stale:
        path.unlink()
