#!/usr/bin/env python3
"""
Generate custom LineageOS boot splash & flat offline battery charging logo.img
for DOOV M2 (MT6765, 480x960 BGRA8888, 46-frame MediaTek logo partition).
"""

import argparse
import math
import struct
import zlib
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

W, H = 480, 960
TEAL = (23, 129, 133, 255)       # LineageOS #178185
TEAL_BRIGHT = (34, 158, 163, 255)
RED = (229, 57, 53, 255)         # #E53935
WHITE = (255, 255, 255, 255)
WHITE_DIM = (120, 120, 120, 255)
BLACK = (0, 0, 0, 255)

# Exact DOOV M2 kpoc_charger inner gauge coordinates verified from stock logo.img:
# Outer shell: x=164..315 (152px), y=372..692 (321px)
# Inner fill:  x=172..306 (135px), y=401..670 (270px)
FILL_X0, FILL_X1 = 172, 306
FILL_Y0, FILL_Y1 = 401, 670
SHELL_X0, SHELL_X1 = 162, 316
SHELL_Y0, SHELL_Y1 = 392, 680
CAP_X0, CAP_X1 = 212, 266
CAP_Y0, CAP_Y1 = 374, 392


def load_font(size: int, bold: bool = True):
    candidates = [
        r"C:\Windows\Fonts\segoeuib.ttf" if bold else r"C:\Windows\Fonts\segoeui.ttf",
        r"C:\Windows\Fonts\arialbd.ttf" if bold else r"C:\Windows\Fonts\arial.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    ]
    for c in candidates:
        if Path(c).exists():
            return ImageFont.truetype(c, size)
    return ImageFont.load_default()


def render_lineage_boot_logo() -> Image.Image:
    """Render crisp 4x supersampled LineageOS emblem + 'LINEAGE' on pure black (480x960)."""
    S = 4
    img = Image.new("RGBA", (W * S, H * S), BLACK)
    d = ImageDraw.Draw(img)

    cx, cy = (W // 2) * S, (H // 2 - 20) * S

    # Iconic LineageOS 3-circle arc emblem (scaled cleanly to ~250px wide on 480px screen)
    # Center ring: outer R=36, inner R=26, solid center dot R=13
    # Left/right rings: offset dx=+-88, dy=+14, outer R=19, inner R=11
    # Connecting curved arc underneath center
    stroke = 8 * S

    # Curved bridge connecting left ring -> center -> right ring (gentle upward arch)
    pts = []
    for t_i in range(0, 61):
        t = -1.0 + 2.0 * (t_i / 60.0)
        px = cx + t * (88 * S)
        py = cy + (14 * S) * (t * t)
        pts.append((px, py))
    d.line(pts, fill=TEAL, width=stroke, joint="curve")

    def draw_ring(x, y, r_out, r_in, fill_center=False, r_dot=0):
        d.ellipse([x - r_out, y - r_out, x + r_out, y + r_out], fill=TEAL)
        d.ellipse([x - r_in, y - r_in, x + r_in, y + r_in], fill=BLACK)
        if fill_center and r_dot > 0:
            d.ellipse([x - r_dot, y - r_dot, x + r_dot, y + r_dot], fill=TEAL)

    # Side circles
    draw_ring(cx - 88 * S, cy + 14 * S, 20 * S, 12 * S)
    draw_ring(cx + 88 * S, cy + 14 * S, 20 * S, 12 * S)
    # Center circle (drawn last so it sits cleanly over the bridge)
    draw_ring(cx, cy, 38 * S, 27 * S, fill_center=True, r_dot=14 * S)

    # Spaced "L I N E A G E" label below emblem
    font = load_font(15 * S, bold=False)
    label = "L  I  N  E  A  G  E"
    bbox = d.textbbox((0, 0), label, font=font)
    tw = bbox[2] - bbox[0]
    d.text((cx - tw // 2, cy + 62 * S), label, fill=TEAL, font=font)

    return img.resize((W, H), Image.Resampling.LANCZOS)


def draw_battery_shell(d: ImageDraw.ImageDraw, S: int):
    """Draw flat white rounded battery outline + terminal cap matching exact kpoc fill cavity."""
    # Top terminal cap (rounded top)
    d.rounded_rectangle(
        [CAP_X0 * S, CAP_Y0 * S, CAP_X1 * S, (CAP_Y1 + 4) * S],
        radius=5 * S,
        fill=WHITE,
    )
    # Outer white shell border (thickness 5px)
    d.rounded_rectangle(
        [SHELL_X0 * S, SHELL_Y0 * S, SHELL_X1 * S, SHELL_Y1 * S],
        radius=14 * S,
        outline=WHITE,
        width=5 * S,
        fill=BLACK,
    )


def draw_lightning(d: ImageDraw.ImageDraw, S: int, color):
    """Draw crisp centered lightning bolt inside battery cavity."""
    cx = (FILL_X0 + FILL_X1) / 2.0
    cy = (FILL_Y0 + FILL_Y1) / 2.0 - 6
    pts = [
        (cx + 8, cy - 48),
        (cx - 24, cy + 4),
        (cx - 2, cy + 4),
        (cx - 10, cy + 48),
        (cx + 24, cy - 6),
        (cx + 2, cy - 6),
    ]
    d.polygon([(x * S, y * S) for x, y in pts], fill=color)


def draw_plug(d: ImageDraw.ImageDraw, S: int, top_y: int):
    cx = W // 2
    # Two prongs
    d.rounded_rectangle([(cx - 14) * S, top_y * S, (cx - 8) * S, (top_y + 18) * S], radius=2 * S, fill=WHITE)
    d.rounded_rectangle([(cx + 8) * S, top_y * S, (cx + 14) * S, (top_y + 18) * S], radius=2 * S, fill=WHITE)
    # Plug body
    d.rounded_rectangle([(cx - 22) * S, (top_y + 16) * S, (cx + 22) * S, (top_y + 44) * S], radius=8 * S, fill=WHITE)
    # Cord
    d.rectangle([(cx - 4) * S, (top_y + 44) * S, (cx + 4) * S, (top_y + 66) * S], fill=WHITE)


def render_battery_frame(
    fill_height_px: int = 0,
    fill_color=TEAL,
    bolt_color=None,
    exclamation: bool = False,
    plug: bool = False,
    top_text: str = "",
    bottom_text: str = "",
) -> Image.Image:
    S = 4
    img = Image.new("RGBA", (W * S, H * S), BLACK)
    d = ImageDraw.Draw(img)
    draw_battery_shell(d, S)

    if fill_height_px > 0:
        fy0 = max(FILL_Y0, FILL_Y1 - fill_height_px)
        d.rounded_rectangle(
            [FILL_X0 * S, fy0 * S, (FILL_X1 + 1) * S, (FILL_Y1 + 1) * S],
            radius=6 * S if fill_height_px > 18 else 3 * S,
            fill=fill_color,
        )
        # Keep top edge crisp & flat when partially filled so kpoc 135x1 bars stack seamlessly
        if fy0 > FILL_Y0 and fill_height_px > 12:
            d.rectangle(
                [FILL_X0 * S, fy0 * S, (FILL_X1 + 1) * S, (fy0 + 8) * S],
                fill=fill_color,
            )

    if bolt_color is not None:
        draw_lightning(d, S, bolt_color)

    if exclamation:
        cx = (FILL_X0 + FILL_X1) // 2
        d.rounded_rectangle([(cx - 7) * S, 462 * S, (cx + 7) * S, 566 * S], radius=5 * S, fill=RED)
        d.ellipse([(cx - 8) * S, 584 * S, (cx + 8) * S, 600 * S], fill=RED)

    if plug:
        draw_plug(d, S, 718)

    if top_text:
        font = load_font(54 * S, bold=True)
        bbox = d.textbbox((0, 0), top_text, font=font)
        tw = bbox[2] - bbox[0]
        d.text(((W * S - tw) // 2, 265 * S), top_text, fill=WHITE, font=font)

    if bottom_text:
        font = load_font(18 * S, bold=False)
        bbox = d.textbbox((0, 0), bottom_text, font=font)
        tw = bbox[2] - bbox[0]
        d.text(((W * S - tw) // 2, 725 * S), bottom_text, fill=WHITE, font=font)

    return img.resize((W, H), Image.Resampling.LANCZOS)


def to_bgra_zlib(im: Image.Image) -> bytes:
    rgba = im.convert("RGBA")
    r, g, b, a = rgba.split()
    bgra = Image.merge("RGBA", (b, g, r, a)).tobytes()
    return zlib.compress(bgra, level=9)


def main():
    parser = argparse.ArgumentParser(description="Build custom 480x960 LineageOS logo.img for DOOV M2.")
    parser.add_argument("--stock-logo", required=True, help="Path to stock DOOV M2 logo.img")
    parser.add_argument("--output", default="logo.img", help="Output path for generated logo.img (default: ./logo.img)")
    parser.add_argument("--preview-dir", default="logo_preview", help="Directory for preview PNGs (default: ./logo_preview)")
    args = parser.parse_args()

    stock_path = Path(args.stock_logo)
    out_path = Path(args.output)
    preview_dir = Path(args.preview_dir)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    preview_dir.mkdir(parents=True, exist_ok=True)

    stock = stock_path.read_bytes()
    mtk_hdr = bytearray(stock[:512])
    base = 512
    count, total_sz = struct.unpack_from("<II", stock, base)
    assert count == 46, f"Expected 46 frames, got {count}"
    offs = [struct.unpack_from("<I", stock, base + 8 + i * 4)[0] for i in range(count)]

    # Start by extracting all 46 compressed blobs from stock (preserving digits 4..14 verbatim)
    frames = []
    for i in range(count):
        s = base + offs[i]
        e = base + (offs[i + 1] if i + 1 < count else total_sz)
        frames.append(stock[s:e])

    # Build custom artwork
    boot_logo = render_lineage_boot_logo()
    boot_blob = to_bgra_zlib(boot_logo)

    # Replace boot splash frames: 0 (uboot), 38 (kernel), and 42..45 (OEM alt slots)
    for idx in (0, 38, 42, 43, 44, 45):
        frames[idx] = boot_blob

    # Low battery / warning frames (1, 2, 3, 39, 40, 41)
    f_low_bolt = render_battery_frame(fill_height_px=12, fill_color=RED, bolt_color=WHITE)
    f_low_dim = render_battery_frame(fill_height_px=12, fill_color=RED, bolt_color=WHITE_DIM)
    f_low_plug = render_battery_frame(fill_height_px=12, fill_color=RED, bolt_color=WHITE_DIM, plug=True)
    f_ov = render_battery_frame(exclamation=True, bottom_text="Error! Please plug out charger!")
    frames[1] = to_bgra_zlib(f_low_bolt)
    frames[2] = to_bgra_zlib(f_low_bolt)
    frames[3] = to_bgra_zlib(f_ov)
    frames[39] = to_bgra_zlib(f_low_bolt)
    frames[40] = to_bgra_zlib(f_low_dim)
    frames[41] = to_bgra_zlib(f_low_plug)

    # Low-battery pulsing frames 25..34 (red flat gauge at bottom)
    for idx in range(25, 35):
        pulse_h = 10 + int(6 * (0.5 + 0.5 * math.sin((idx - 25) * math.pi / 4.5)))
        f_pulse = render_battery_frame(fill_height_px=pulse_h, fill_color=RED)
        frames[idx] = to_bgra_zlib(f_pulse)

    # Base charging frame 35 (exact match to kpoc base fill y=617..670 -> 54px teal bar)
    f_chg_base = render_battery_frame(fill_height_px=54, fill_color=TEAL)
    frames[35] = to_bgra_zlib(f_chg_base)

    # Frame 36: 135x1 flat LineageOS teal fill line
    im_line = Image.new("RGBA", (135, 1), TEAL)
    frames[36] = to_bgra_zlib(im_line)

    # Frames 15..24: 135x24 flat LineageOS teal wave cap (clean subtle brightness breath)
    for k, idx in enumerate(range(15, 25)):
        im_wave = Image.new("RGBA", (135, 24), BLACK)
        dw = ImageDraw.Draw(im_wave)
        # Subtle smooth wave height between 14..20 px filled with TEAL
        wave_top = 4 + int(3 * (1.0 - math.sin(k * math.pi / 9.0)))
        dw.rectangle([0, wave_top, 134, 23], fill=TEAL)
        dw.rectangle([0, wave_top, 134, min(23, wave_top + 2)], fill=TEAL_BRIGHT)
        frames[idx] = to_bgra_zlib(im_wave)

    # Frame 37: 100% full battery
    f_full = render_battery_frame(fill_height_px=(FILL_Y1 - FILL_Y0 + 1), fill_color=TEAL, top_text="100%")
    frames[37] = to_bgra_zlib(f_full)

    # Repack MediaTek logo table: [count][total_size][off_0..off_45][blobs...]
    hdr_sz = 8 + 4 * count
    cur_off = hdr_sz
    new_offs = []
    for blob in frames:
        new_offs.append(cur_off)
        cur_off += len(blob)
    total_payload = cur_off

    table = bytearray(struct.pack("<II", count, total_payload))
    for o in new_offs:
        table += struct.pack("<I", o)
    payload = bytes(table) + b"".join(frames)
    assert len(payload) == total_payload

    # Update MTK 512-byte partition header dsize (offset 4)
    struct.pack_into("<I", mtk_hdr, 4, len(payload))
    final_img = bytes(mtk_hdr) + payload
    # Pad to 4 KiB alignment (well within 11,534,336 B logo partition)
    pad = (-len(final_img)) % 4096
    final_img += b"\x00" * pad
    assert len(final_img) <= len(stock), "logo.img exceeds partition size!"

    out_path.write_bytes(final_img)
    print(f"Built {out_path} ({len(final_img):,} bytes, payload={len(payload):,} bytes)")

    # Save visual preview contact sheet (8 key frames: 0, 2, 3, 25, 35, 37, 38, 41)
    samples = [boot_logo, f_low_bolt, f_ov, render_battery_frame(14, RED), f_chg_base, f_full, boot_logo, f_low_plug]
    tw, th = 160, 320
    sheet = Image.new("RGB", (4 * tw, 2 * th), (30, 30, 30))
    for i, im in enumerate(samples):
        r, c = divmod(i, 4)
        sheet.paste(im.resize((tw, th), Image.Resampling.LANCZOS).convert("RGB"), (c * tw, r * th))
    sheet_path = preview_dir / "sheet_m2_custom.png"
    sheet.save(sheet_path)
    print(f"Saved preview sheet: {sheet_path}")


if __name__ == "__main__":
    main()
