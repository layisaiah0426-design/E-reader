# E-ink Display Firmware — STARTER

Starter Arduino firmware for Isaiah's LILYGO T5 E-Paper S3 Pro Lite e-ink
device. **This is a starter skeleton, not finished firmware.** The core
plumbing is real — display init, WiFi multi-network, hosted JSON fetch,
home screen, touch, power sleep to photo, backlight, timer, reader modes —
but most app screens are marked TODO and are not yet implemented. See
`docs/DESIGN.md` for the full locked design, and the TODO list at the bottom
of this file.

## Hardware

- Board: LILYGO T5 E-Paper S3 Pro Lite (T5 S3 Pro Lite [K273])
- MCU: ESP32-S3-WROOM-1, 16 MB flash / 8 MB PSRAM
- Display: 4.7" ED047TC1 e-paper, 540 x 960, 16 grey levels
- Touch: GT911 capacitive, two-point
- Battery: 1500 mAh built-in, MagSafe + USB-C charging
- Storage: TF / microSD slot (books live here)
- Backlight: warm-toned front light
- Buttons: RST, BOOT (GPIO 0 / io0), io21 (user button)
- Home: capacitive Home circle below the screen (not a physical click)
- Power: side power button — off = Isaiah + Shelby snow photo + time/date

No GPS, no LoRa on the Lite. WiFi + BLE 5 only.

## How it works (locked design)

- Data comes from a **hosted page the assistant updates** — the device
  fetches one JSON file over WiFi. It does not talk to Canvas, Google
  Calendar, Spotify, or Ground News directly.
- Fetch schedule: **each morning + tap Refresh**. Refresh opens a checkbox
  picker (Digest, Calendar, Homework, News, Flashcards, Reader) so only
  the checked items are fetched.
- WiFi: first-time setup is a **hotspot on the phone** (device makes its
  own WiFi, you join it on the phone and type the home WiFi there). The
  device remembers **both** Las Vegas home WiFi and the Rexburg apartment
  WiFi and connects to whichever it sees.
- Power button: off shows the Isaiah + Shelby snow photo (with time/date)
  as a picture frame. **No auto timeout** — the screen stays on the last
  page (a book, etc.) because e-ink holds the image with no power.
- Home circle (capacitive): Home. io21 button: warm backlight on/off.
  RST / BOOT are not daily buttons.
- Books: send a book file to the assistant, it is hosted, the device
  downloads it over WiFi to the SD card. TF card is the main book store.

## Flashing

### PlatformIO (recommended)

```sh
cd e-ink-firmware
pio run --target upload
```

`platformio.ini` is set up for `esp32-s3`, Arduino framework, with the
LilyGo EPD47 / GxEPD2 / ArduinoJson libraries. See `platformio.ini` for
the exact library versions.

### Arduino IDE

1. Install the ESP32 board package (Espressif).
2. Select board **ESP32S3 Dev Module**, USB CDC On Boot: Enabled.
3. Install libraries: `LilyGo-EPD47`, `GxEPD2`, `ArduinoJson`, `Button2`.
   Note: check the LilyGo wiki for the Lite before flashing — do not assume
   the basic T5 board's Arduino-ESP32 core version constraint applies.
4. Open `e-ink-display/e-ink-display.ino`, set your WiFi in
   `src/config.h` (or use hotspot setup), and upload over USB-C.

### Download mode (if upload fails)

Hold **BOOT (GPIO 0)**, press **RST**, release RST, release BOOT, then
click Upload.

## First run

1. Flash over USB-C.
2. On first boot with no saved WiFi, the device starts a hotspot
   (`EINK-SETUP`, see `src/config.h`). Join it on your phone, open the
   setup page, enter your home WiFi (and Rexburg apartment WiFi).
3. The device saves both networks, restarts, connects, and fetches the
   hosted JSON.
4. Put books on the TF card, or send a book file to the assistant — it
   will be hosted and the device downloads it to the SD card on the next
   Refresh.

## Hosted-page JSON format

The device fetches `HOSTED_BASE_URL/data.json` (see `src/config.h`).
It expects a JSON object like:

```json
{
  "generated_at": "2026-12-08T07:00:00-07:00",
  "digest": {
    "date": "2026-12-08",
    "classes": [
      {"title": "Physics", "room": "ROM 126", "start": "12:45", "end": "13:45"}
    ],
    "homework": [
      {"title": "Quiz 20", "course": "PHIL 110", "due": "2026-12-08T13:00:00-07:00"}
    ],
    "news": [
      {"headline": "…", "summary": "One-line summary.", "phone": false}
    ]
  },
  "calendar": {
    "events": [
      {"title": "Physics", "start": "2026-12-08T12:45:00-07:00",
       "end": "2026-12-08T13:45:00-07:00", "room": "ROM 126",
       "type": "class", "recap": "Key points from last lecture…"}
    ]
  },
  "homework": [
    {"title": "Quiz 20", "course": "PHIL 110",
     "due": "2026-12-08T13:00:00-07:00"}
  ],
  "news": [
    {"headline": "…", "summary": "One-line summary.", "phone": false}
  ],
  "flashcards": [
    {"deck": "PHIL 110", "front": "…", "back": "…", "trick": "…"}
  ],
  "books": [
    {"title": "…", "file": "books/example.epub", "url": "https://…/example.epub"}
  ]
}
```

Field notes:

- `type` for calendar events is `class`, `work`, or `other` (classes are
  solid black, work is hatched, other is outlined).
- `recap` is the before-class recap, shown when you tap a calendar event.
- `news[].phone` is the ★ PHONE mark — headlines the user wants to read
  further on their phone.
- `books[].url` is only used when a book is not already on the SD card;
  the device downloads it to `/books/` on the card.

## Project layout

```text
e-ink-firmware/
  README.md                  this file
  platformio.ini             PlatformIO project (esp32-s3, Arduino)
  .gitignore
  e-ink-display/
    e-ink-display.ino        main sketch: setup(), loop(), screens, touch
  src/
    config.h                 pins, WiFi placeholders, hosted URL, constants
    data.h / data.cpp        hosted-JSON structs + parsing + fetch
  docs/
    DESIGN.md                full locked design list
  data/
    sleep-photo.jpg          (add later) Isaiah + Shelby snow photo,
                             540x960, 16-grey, for the off / picture-frame
                             screen — NOT included in this repo
```

## Status — what is implemented vs TODO

Implemented in this starter:

- Display init (GxEPD2 / LilyGo EPD47 style), 540x960, full-refresh
  discipline (full refresh every few page turns)
- WiFi multi-network connect (Las Vegas + Rexburg placeholders), hotspot
  setup mode stub
- Hosted JSON fetch over HTTP, JSON parsing into Digest / Calendar /
  Homework / News / Flashcards structs (`src/data.*`)
- Home screen draw: iPhone-style status bar (time, battery, WiFi) + tiles
  in the locked order
- Touch: tap tiles, tap right = next / tap left = back in Reader,
  swipe detection stub
- Reader: page mode + endless Scroll mode (tap/swipe up/down a couple of
  lines), bottom shows page % + time left, font size from Settings
- General timer: presets 5/15/25/45 + custom, on done the screen flashes
  1 second and displays "Timer Done"
- Power sleep: power button sleeps to the photo + time/date screen, no
  auto timeout
- Home circle: Home. io21 button: warm backlight on/off.
- Battery: warn at 20%
- Control Center: drag down from top right (WiFi, backlight, Refresh,
  battery) — drawing + touch stub
- Settings: general Settings + per-app settings stubs

TODO (not implemented, design only — see `docs/DESIGN.md`):

- Spotify remote (Now Playing + queue) — needs Spotify auth / hosted relay
- Games: Chess, Sudoku, Solitaire, Minesweeper, 2048, Blackjack,
  Trail West, Pixel Pet, Poker — none implemented; save-progress design
  is in `docs/DESIGN.md`
- Calendar Day/Week/Month views and Google-Calendar-style time blocks
  (data structs exist; drawing is a stub)
- Morning Digest screen (order Classes → Homework → News)
- Flashcards UI (decks from Notion, Shuffle / In Order)
- Habits UI (Scripture, Workout, Run, Read)
- News UI (headlines + 1-line summary, ★ PHONE marking)
- Weather app
- Capture: on-screen keyboard + sync to Notion later
- Book download to SD card + EPUB parsing (book file handling)
- WiFi hotspot setup web page (currently a stub)
- Real sleep-photo image (`data/sleep-photo.jpg` — add the photo file;
  do not commit personal photos unless you mean to)

Do not treat this starter as install-ready firmware. It is the structure
to build on.
