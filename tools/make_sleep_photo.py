#!/usr/bin/env python3
"""Make the sleep-photo asset for the LILYGO T5 E-Paper S3 Pro Lite.

Reads a photo, centre-crops to 9:16, resizes to exactly 540x960,
converts to grayscale and Floyd-Steinberg dithers to the panel's
16 grey levels, then writes the raw 4bpp framebuffer the firmware
reads from the SD card root as /sleep-photo.raw:

  540*960/2 = 259200 bytes, row-major, high nibble = left pixel,
  nibble = grey level 0 (black) .. 15 (white) -- the same layout
  as Ui's framebuffer (src/ui.cpp), so the firmware can stream the
  file straight into the framebuffer and overlay time/date.

Usage:
  python3 tools/make_sleep_photo.py INPUT.jpg [OUTPUT.raw]

Default output: data/sleep-photo.raw (copy that file to the root
of the TF card as sleep-photo.raw). The processed photo is
personal: data/sleep-photo.raw is gitignored -- do not commit it
unless you mean to publish the photo. Requires Pillow.
"""
import sys
from pathlib import Path

W, H = 540, 960


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    src = Path(sys.argv[1])
    out = Path(sys.argv[2]) if len(sys.argv) > 2 else Path("data/sleep-photo.raw")
    try:
        from PIL import Image, ImageOps
    except ImportError:
        print("Pillow is required: pip install Pillow", file=sys.stderr)
        return 1

    im = Image.open(src)
    im = ImageOps.exif_transpose(im).convert("L")
    # Centre-crop to 9:16 (540x960), then resize to exact panel size.
    target = W / H
    w, h = im.size
    if w / h > target:  # too wide: crop width
        cw = int(h * target)
        x0 = (w - cw) // 2
        im = im.crop((x0, 0, x0 + cw, h))
    else:  # too tall: crop height
        ch = int(w / target)
        y0 = (h - ch) // 2
        im = im.crop((0, y0, w, y0 + ch))
    im = im.resize((W, H), Image.LANCZOS)
    # Gentle contrast stretch: e-ink grey range is narrower than a
    # photo print, and the snow should reach near-white (level 15).
    im = ImageOps.autocontrast(im, cutoff=1)

    # Floyd-Steinberg dither to 16 grey levels (0,17,...,255).
    px = [[float(v) for v in row] for row in
          (list(im.getdata())[i * W:(i + 1) * W] for i in range(H))]
    levels = [[0] * W for _ in range(H)]
    for y in range(H):
        for x in range(W):
            old = px[y][x]
            lvl = max(0, min(15, round(old / 17.0)))
            levels[y][x] = lvl
            err = old - lvl * 17.0
            if x + 1 < W:
                px[y][x + 1] += err * 7 / 16
            if y + 1 < H:
                if x > 0:
                    px[y + 1][x - 1] += err * 3 / 16
                px[y + 1][x] += err * 5 / 16
                if x + 1 < W:
                    px[y + 1][x + 1] += err * 1 / 16

    raw = bytearray(W * H // 2)
    for y in range(H):
        for x in range(0, W, 2):
            raw[(y * W + x) // 2] = (levels[y][x] << 4) | levels[y][x + 1]
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(raw)
    used = sorted({lvl for row in levels for lvl in row})
    print(f"{src} -> {out}: {W}x{H}, {len(raw)} bytes, "
          f"grey levels used: {len(used)} {used}")
    print("Copy it to the TF card root as /sleep-photo.raw")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
