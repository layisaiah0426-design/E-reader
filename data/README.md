# data/

The sleep / picture-frame photo lives on the TF card, not in the
firmware: copy `sleep-photo.raw` from this folder to the **root of
the TF card** as `/sleep-photo.raw`. The power-button screen reads
it full-bleed (540x960, 16 grey) with time/date on top. If the
file is missing or the wrong size, the device draws a placeholder
with these instructions instead.

`sleep-photo.raw` is exactly 259,200 bytes: raw 4bpp framebuffer,
row-major, high nibble = left pixel, nibble = grey level
0 (black) .. 15 (white) — the same layout as the UI framebuffer,
so it streams straight to the panel.

Regenerate it from the original photo (centre-crop 9:16, resize
540x960, Floyd-Steinberg dither to 16 grey levels):

```sh
python3 tools/make_sleep_photo.py path/to/photo.jpg data/sleep-photo.raw
```

The original Isaiah + Shelby snow photo is at
`~/workspace/user/files/24917F43-F0BB-44BB-8654-D4E70B489621-photo-7C1CBC1D-D11E-4E16-A954-06F0A10E125B.jpg`
and a processed 540x960 preview is at
`~/workspace/your_files/eink-lock-screen-preview.jpg`.

Do NOT commit personal photos unless you mean to publish them —
`data/sleep-photo.raw` (and the old `data/sleep-photo.jpg`) are in
`.gitignore`. The firmware never embeds the photo, so swapping it
never needs a reflash: replace the file on the card.
