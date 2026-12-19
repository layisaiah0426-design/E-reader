# E-ink Display Firmware

Arduino firmware for Isaiah's LILYGO T5 E-Paper S3 Pro Lite e-ink
device. The app layer is implemented — Calendar, Digest, News,
Homework, Flashcards, Habits, Weather, Capture, Settings, Control
Center, Spotify remote, all 9 games, Reader (TXT + EPUB incl. deflated
entries + PDF text extraction),
upload-your-own-books over local WiFi (PIN-protected),
hotspot WiFi setup, over-the-air software updates, and the
sleep-photo picture frame.

**Hardware bring-up (2026-12-19):** the Lite shares the Pro
schematic (TPS65185 + PCA9535 + BQ25896/BQ27220 + GT911 + PCF8563,
LoRa/GPS not fitted) — it is not the basic T5-4.7 S3, and the Lite
wiki pin table copied from that board does not apply. The
ED047TC1 is a parallel-bus panel, so GxEPD2 (SPI) was removed;
display refresh now goes through **epdiy** (`epd_board_v7`) in
`src/hw.*`, with real framebuffer rendering in `src/ui.*`, GT911
touch, PCA9535 function button, BQ27220 battery, PCF8563 clock,
board-pin SD, and BL_EN backlight PWM. The device build is the
`esp32-s3-lite` PlatformIO env (see Flashing); it **compiles
against epdiy 2.0.0** (2026-12-19, see Status) but has **not yet
been tested on hardware**.
See `docs/DESIGN.md` for the full locked design, and the Status
section at the bottom of this file.

## Hardware

- Board: LILYGO T5 E-Paper S3 Pro Lite (T5 S3 Pro Lite [K273])
- MCU: ESP32-S3-WROOM-1, 16 MB flash / 8 MB PSRAM
- Display: 4.7" ED047TC1 e-paper, 540 x 960, 16 grey levels
- Touch: GT911 capacitive, two-point
- Battery: 1500 mAh built-in, MagSafe + USB-C charging
- Storage: TF / microSD slot (books live here)
- Backlight: warm-toned front light
- Buttons: RST, BOOT (GPIO 0 / io0), function button S3 (PCA9535 IO1_2;
  there is no io21 button — GPIO21 is SD MISO)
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
- Home circle (capacitive): Home. Function button: warm backlight on/off.
  RST / BOOT are not daily buttons.
- Books: upload your own .epub/.txt/.pdf files yourself over local WiFi
  (Reader -> Upload books, see below), copy them straight onto the TF
  card, or send a book file to the assistant to be hosted for the
  device to download. TF card is the main book store.

## Flashing

### PlatformIO (recommended)

```sh
cd e-ink-firmware
pio run -e esp32-s3-lite --target upload   # THE DEVICE BUILD
pio device monitor                          # 115200, watch bring-up logs
```

Two envs in `platformio.ini`: `esp32-s3-lite` is the device build
(epdiy display driver, espressif32 6.5.0 / Arduino core 2.0.14 —
the versions the official T5S3-4.7-e-paper-PRO repo builds with;
first build downloads the platform + epdiy, so it needs internet).
`esp32-s3` (default) builds the same code without epdiy for logic
work — flashing it leaves the screen blank. Hold **BOOT** at
power-on for the display test pattern (orientation/grey/touch).

Partitions: both envs use `default_16MB.csv`, which already has
two 6.25 MB OTA app slots (app0/app1) + otadata — that is what
makes WiFi software updates possible. The **first OTA-capable
firmware must be flashed by USB cable**; after that, updates can
come over WiFi (Settings -> Software update, below).

### Arduino IDE

1. Install the ESP32 board package (Espressif).
2. Select board **ESP32S3 Dev Module**, USB CDC On Boot: Enabled.
3. Partition scheme: one with **two OTA app slots** matching
   `default_16MB.csv` (app0/app1 6.25 MB each). A single-app
   scheme such as "16M Flash (3M APP/9.9MB FATFS)" breaks OTA
   updates — PlatformIO is the supported route.
4. Install libraries: `ArduinoJson` and epdiy
   (https://github.com/vroland/epdiy), and define `EINK_USE_EPDIY=1`.
   Use Arduino-ESP32 core **2.0.14** (official Pro/Lite repo version).
   The basic T5 board's v2.0.5–v2.0.15 rule is for that other board.
5. Open `e-ink-display/e-ink-display.ino`, set your WiFi in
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
4. Sleep photo: copy `data/sleep-photo.raw` to the **root of the
   TF card** as `/sleep-photo.raw` (see `data/README.md`). Without
   it the power-button screen shows a drawn placeholder with
   instructions instead of the photo.
5. Add your own books: Reader -> **Upload books** (below), copy
   .epub/.txt/.pdf files into `/books` on the TF card, or send a book file
   to the assistant — it will be hosted and the device downloads it to
   the SD card on the next Refresh.

## Upload your own books

No assistant or hosted page needed — the device serves the upload
page itself:

1. Insert a TF / microSD card (books live in `/books` on it). No
   card = the Upload screen says so and nothing starts.
2. On the device: **Reader -> Upload books** (also in Settings, and
   in Reader per-app settings).
3. The screen shows a **QR code** of the upload address — scan it
   with your phone camera to open the page (the address, like
   `http://192.168.1.123/`, is also shown as text underneath). If
   no known WiFi is available, the device makes its own WiFi,
   **EINK-UPLOAD**: join that on your phone first, then scan the
   QR code (it opens `http://192.168.4.1/`; the page may also pop
   up by itself). The screen also shows a **random 4-digit PIN**
   (new every time you open Upload books).
4. **Type that PIN on the web page** (once — the page keeps it and
   sends it with every upload, list refresh and delete). Until
   then the page shows no book names and uploads/deletes are
   refused with a clear "Wrong PIN" error; nothing is written or
   deleted. 10 wrong tries pause PIN checks for 30 seconds.
5. **Drop your own .epub / .txt / .pdf files onto the page**, or
   tap to choose them — several at once is fine, they upload one
   after another with a progress bar each (a plain form remains
   for browsers without JavaScript). Other file types are
   rejected. Files stream to the card (64 MB cap each); a name
   that already exists is kept as `name-1`, `name-2`, etc. instead
   of overwriting. The page shows success/failure per file, lists
   the books on the card, and can delete them.
6. Tap **Exit** on the device (or the Home circle). The upload page
   stops, and the Reader re-scans `/books` — new books are in the
   list, no reboot needed.

Notes: the upload page only runs while the Upload screen is open;
while it is open, anyone on the same WiFi (or in range of the open
EINK-UPLOAD hotspot) can open the page, but upload/list/delete
need the PIN shown only on the device screen (the QR code just
opens the locked page). It is a 4-digit PIN over plain local
HTTP — a casual-neighbour guard, not protection against network
sniffing — so still exit when done; the PIN dies with the
session. Copying
files directly onto the TF card in `/books` also works. EPUB
(including the usual compressed/deflated entries), TXT and PDF all
open in the Reader. PDF support is best-effort **text extraction**
on the device (FlateDecode content streams, Tj/TJ text): normal
text PDFs read like a TXT book, with the extracted text cached in
`/books/.cache/` so re-opening is fast. Scanned / image-only PDFs
have no text to extract and show a clear message instead of blank
pages; PDFs with custom-encoded fonts may extract garbled text;
encrypted / password-protected PDFs are refused (no decryption).

## Backup & restore

Also on the Upload books page (same QR + PIN; **Settings ->
Backup / restore** and Reader per-app settings open that page):

- **Download backup** saves one ZIP (`eink-backup.zip`) with your
  library metadata, shelves, saved words, reading stats,
  bookmarks/highlights, reading progress, settings, FSRS
  flashcard state, habits and queued Capture notes. Tick
  **Include books + covers** to also pack the book files and
  cover pictures; by default no book files are included, so the
  backup stays small. It is a plain ZIP (stored entries) — you
  can open it on a computer to check what is inside.
- **Restore**: choose a backup ZIP on the page. The device
  validates the whole file first (ZIP structure, checksum of
  every entry, backup format/version, expected file list, JSON
  parses) and shows a summary; **nothing is applied until you
  tap Apply restore**. Applying stages files on the card and
  renames them into place, then writes settings/progress/
  habits, so a corrupt or wrong file changes nothing. A backup
  without books keeps the book files already on the card; a
  backup with books overwrites same-name books/covers.
- Backups are capped at 512 MB on restore. Keep the ZIP somewhere
  safe (phone/computer) — it is not encrypted, and it does not
  contain WiFi passwords.

## Software update (OTA)

**Settings -> Software update** shows the installed version
(`FIRMWARE_VERSION` in `src/config.h`, currently 1.0.0). Tap
**Check for updates**: the device fetches
`HOSTED_BASE_URL/firmware/version.json`, a small manifest the
host publishes next to `data.json`:

```json
{
  "version": "1.0.1",
  "url": "/firmware/firmware-1.0.1.bin",
  "notes": "What changed in this release.",
  "sha256": "<hex sha256 of the .bin file>"
}
```

`url` may be absolute or relative to `HOSTED_BASE_URL`;
`sha256` is optional but strongly recommended. If the manifest
version is newer, the screen shows it with the notes and an
**Install update** button — nothing downloads without that tap.
Install streams the `.bin` over WiFi into the inactive OTA app
slot with progress on screen, verifies the sha256 (when given)
before finishing, then reboots into the new firmware. Books,
settings and saves are untouched.

Never-brick rules: the running firmware is never overwritten —
the new slot only becomes bootable after a complete, valid
write. A bad download (wrong file type, truncated, checksum
mismatch, WiFi drop) aborts with a clear on-screen error and the
device keeps running the old firmware. Honest limits: HTTPS
certificates are not pinned/verified (same as the hosted-JSON
fetch), so the sha256 proves the `.bin` matches the manifest,
not who published it — only point `HOSTED_BASE_URL` at a host
you trust. The `.bin` must fit one 6.25 MB OTA slot (current
build ~1.6 MB). Publishing an update = build
`pio run -e esp32-s3-lite`, upload `.pio/build/esp32-s3-lite/firmware.bin`
plus a `version.json` with its sha256 (`sha256sum firmware.bin`)
to the hosted page, and bump `FIRMWARE_VERSION` in the source
before building. Until `HOSTED_BASE_URL` is set to the real
hosted page (it is still the `example.com` placeholder), the
check screen says so plainly.

## Sleep photo (power button)

Power = Isaiah + Shelby snow photo full-bleed (540x960, 16 grey,
Floyd-Steinberg dithered) + time/date, as a picture frame. No
auto timeout — only the power button goes there; tap or the Home
circle wakes to Home. The photo is **not embedded in the
firmware**: it is `/sleep-photo.raw` on the TF card (raw 4bpp,
259,200 bytes), generated by `tools/make_sleep_photo.py` into
`data/sleep-photo.raw` for copying to the card root. That keeps
the personal photo out of the repo and lets it be swapped
without reflashing. Missing/wrong-size file (or no card) = a
drawn placeholder with copy instructions, still with time/date.

## Reader — Apple Books-style library

The Reader aims for the Apple Books feature set that e-ink hardware
allows:

- **Library**: Continue Reading card (progress bar, % + estimated
  minutes left), reading-goal header (minutes today vs goal, pages
  today, streak days), list view or cover-grid view with **real
  covers**: a picture you choose on the Upload page wins; else an
  EPUB's embedded cover is extracted and decoded on-device
  (**JPEG and PNG** — PNG greyscale/RGB/RGBA/palette with alpha
  over white; interlaced or 16-bit PNGs keep the placeholder)
  the first time
  the book is listed/opened and cached in `/books/.covers/`
  (180x270 raw 4bpp, 16 greys, 24,300 bytes per cover); else a
  grayscale initials placeholder. PDF first-page covers are not
  rendered — choose a picture for PDFs. Removing a cover on the
  upload page keeps the placeholder (no silent re-extraction).
- **Sort / filter / shelves**: sort by title, recently opened, or
  recently added; filter All / Reading / Finished / Want to Read;
  named shelves (collections) you create and assign books to from
  each book's details page (tap `>` / `i`). Reading status is
  per book and flips to Finished automatically at the end.
- **In a book**: tap the middle of the page for the book menu —
  Contents (EPUB NCX/nav table of contents, else chapter titles,
  else detected headings, else even sections), Bookmarks (multiple
  per book, tap to jump), Highlights & Notes (tap a line to
  highlight its paragraph, optional note, export as `.txt` to
  `/books`), Search in book (match count, snippets, prev/next),
  Look up word (small built-in offline dictionary with original
  definitions; unknown words save to a Saved words list for later),
  Appearance (Aa), Book details, Library.
- **Appearance**: font size, **font family — Sans (classic 5x7),
  Serif, or Mono** (proportional DejaVu-derived bitmaps, see
  below; lines re-wrap to the font's real pixel widths, place
  kept), line spacing, margins, justification, theme (white /
  light grey / dark inverted), page-turn flash, page or
  endless-scroll mode, reading goal — persisted, applied live,
  also in Reader per-app settings. Serif/Mono cover ASCII +
  Latin-1 + common punctuation (curly quotes, dashes, ellipsis);
  other characters show as `?`.
- **Dyslexia-friendly preset** (Aa settings, one tap): wider
  letter + word spacing, bold glyphs, wide line spacing, wide
  margins, left-aligned (no justification), and a **reading
  ruler** — a grey band + underline on the current line; tap
  right/left (or swipe) moves the ruler line by line, and at the
  page edge the next tap turns the page. Individual Aa rows stay
  adjustable after turning it on, and it works in every font
  family. Honest limit: none of the three fonts is a
  dyslexia-specific typeface — the preset is spacing, weight
  and the ruler.
- Library metadata, shelves, saved words and daily stats persist
  in `/books/.library.json`; bookmarks/highlights per book in
  `/books/.annotations/` (NVS fallback for both).

Honest limits: no book store, no audiobooks (no speaker), no colour
covers/highlights (grayscale panel), no cloud sync, highlights are
whole-paragraph (precise text selection is impractical at e-ink
refresh rates), and the offline dictionary is a small wordlist, not
a full dictionary.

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
  ],
  "weather": {
    "location": "Rexburg, ID", "condition": "Snow", "temp_c": -4,
    "high_c": -1, "low_c": -9, "humidity": 72, "wind_kph": 14,
    "updated_at": "2026-12-08T07:00:00-07:00",
    "forecast": [
      {"day": "Tue", "condition": "Snow", "high_c": -1, "low_c": -9}
    ]
  },
  "spotify": {
    "playing": true,
    "track": {"title": "…", "artist": "…", "duration_sec": 210},
    "position_sec": 42, "volume": 50,
    "queue": [{"title": "…", "artist": "…", "duration_sec": 180}]
  }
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
- `weather` feeds the separate Weather app (current + 5-day forecast).
- `spotify` feeds the Spotify remote (Now Playing + queue). The device
  sends play/pause/skip/volume commands back via POST to
  `HOSTED_BASE_URL/spotify-cmd` — the **server side of that relay is
  TODO and not in this repo** (see Status below).
- Flashcard ratings go back the same way: on the morning fetch the
  device POSTs its FSRS card states + review log to
  `HOSTED_BASE_URL/flashcard-ratings` — **server side TODO** (see
  Status). Scheduling itself is fully on-device (`src/fsrs.*`).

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
    main.cpp                 PlatformIO entry point (includes the .ino)
    hw.h / hw.cpp            board layer: epdiy display, GT911 touch,
                             PCA9535 button, BQ27220, RTC, SD, backlight
    font5x7.c               vendored 5x7 font (Adafruit GFX, BSD)
    reader_fonts.h          GENERATED Serif/Mono Reader bitmaps
                            (DejaVu-derived; see tools/ + license
                            notice in the header)
    data.h / data.cpp        hosted-JSON structs + parsing + fetch
    ui.h / ui.cpp            display abstraction: real 540x960 4bpp
                             framebuffer rendering + test pattern
    types.h                  Settings / Weather / Spotify / Capture types
    timeutil.h / .cpp        ISO 8601 parsing + date math
    store.h / .cpp           persistence (NVS + SD): settings, habits,
                             captures, game saves
    calendar.h / .cpp        Google Calendar style Day/Week/Month
    content.h / .cpp         Digest, News, Homework, Flashcards
                             (FSRS mode + ambient desk mode), Habits
    fsrs.h / fsrs.cpp        FSRS-5 spaced repetition: Again/Hard/
                             Good/Easy scheduling, per-card state,
                             review log, daily goal, sync payload
    system_apps.h / .cpp     Weather, Capture, Settings, Control Center
    spotify.h / .cpp         Spotify remote (Now Playing + queue)
    games_a.h / .cpp         Chess, Sudoku, Solitaire, Minesweeper
    games_b.h / .cpp         2048, Blackjack, Trail West, Pixel Pet, Poker
    reader.h / .cpp          Apple-Books-style library + EPUB/TXT/PDF
                             reader, WiFi book download
    reader_features.h/.cpp   pure logic: TOC/search/sort/bookmarks/
                             streak/offline dictionary (host-tested)
    pdf_text.h / .cpp        best-effort PDF text extraction
    book_upload.h / .cpp     upload your own books over local WiFi
                             (QR code + session PIN on screen,
                             drag-and-drop page, cover pictures)
    book_cover.h / .cpp      book covers: /books/.covers/*.raw
                             (180x270 4bpp), embedded EPUB JPEG +
                             PNG decode, chosen-picture storage
    backup.h / .cpp          backup/restore ZIP: plan, stream,
                             validate (CRC + whitelist), apply
    backup_logic.h           pure ZIP stored-entry encode/decode
                             + CRC32 (host-tested)
    cover_logic.h            pure cover math (pack/crop/stem,
                             host-tested)
    ota_update.h / .cpp      Settings -> Software update: manifest
                             check + WiFi OTA install (sha256-verified)
    sleep_photo.h / .cpp     power/off screen: /sleep-photo.raw from
                             SD full-bleed + time/date, placeholder
                             fallback
    qr_code.h / .c           vendored QR encoder (ricmoo, MIT)
    wifi_setup.h / .cpp      hotspot setup web page (first boot)
  docs/
    DESIGN.md                full locked design list
  tools/
    make_sleep_photo.py      photo -> data/sleep-photo.raw (540x960
                             4bpp, 16-grey FS dither) for the SD card
    make_reader_fonts.py     DejaVu Serif/Mono TTFs ->
                             src/reader_fonts.h bitmaps
  data/
    README.md                how the sleep photo file works
    sleep-photo.raw          processed Isaiah + Shelby snow photo —
                             copy to TF card root; gitignored, NOT
                             committed (personal photo)
```

## Status — what is implemented vs TODO

**Compiles: both envs YES (2026-12-19).** `pio run -e esp32-s3`
(no epdiy, logic build) succeeds: `firmware.bin` 1,722,416 bytes;
RAM 18.7% (61,200 / 327,680), Flash 25.7% (1,681,026 / 6,553,600,
default_16MB partitions). `pio run -e esp32-s3-lite` (the device
build, espressif32 6.5.0 / Arduino core 2.0.14 + epdiy) also
succeeds: `firmware.bin` 1,459,296 bytes; RAM 17.4%
(57,144 / 327,680), Flash 22.3% (1,458,929 / 6,553,600). Two
device-build fixes were needed: epdiy is pinned to **2.0.0**
(2.1.3/master need ESP-IDF 5's `driver/i2c_master.h`, absent in
core 2.0.14), and the lite env compiles project code as
gnu++17 (core 2.0.14 defaults to gnu++11, which rejects the app
code's aggregate initialisation). Honest caveat: in the build
environment used, PlatformIO's own git clone of epdiy (with its
KiCad submodules) timed out, so the successful lite build used
the identical epdiy 2.0.0 tag shallow-cloned locally and
symlinked in; `platformio.ini` keeps the normal
`epdiy=https://github.com/vroland/epdiy.git#2.0.0` dependency,
which should install cleanly on a normal connection. Still
**not verified install-ready** until flashed and the BOOT-held
test pattern + touch pass on the real Lite.

Implemented:

- Display (`src/ui.*` + `src/hw.*`): real portrait 540x960 4bpp
  framebuffer rendering (vendored 5x7 font), rotated into the
  panel frame and refreshed via epdiy (`epd_board_v7` /
  ED047TC1, GC16 full / DU partial, full every 4 partials).
  GxEPD2 removed — SPI driver, wrong for this parallel panel.
- Touch: GT911 raw I2C (0x5D, INT=3, RST=9) -> tap/swipe/Home
  circle; function button via PCA9535 IO1_2 -> backlight;
  BQ27220 battery %; PCF8563 clock; SD on board SPI pins
  (14/21/13/12); BL_EN (GPIO11) backlight PWM. Hold BOOT at
  power-on for the orientation/grey/touch test pattern.
- WiFi multi-network connect (Las Vegas + Rexburg, saved via hotspot
  setup), hotspot setup web page with captive-portal DNS
  (`src/wifi_setup.*`)
- Hosted JSON fetch over HTTP, JSON parsing into Digest / Calendar /
  Homework / News / Flashcards / Weather / Spotify structs (`src/data.*`)
- Home screen: iPhone-style status bar (time, battery, WiFi) + tiles
  in the locked order
- Calendar: Day / Week / Month, time blocks sized by real start/end,
  classes solid black, work hatched, other outlined, NOW line, tap an
  event for details + before-class recap
- Morning Digest (Classes → Homework → News), News (headlines +
  1-line summary, ★ PHONE marking that persists), Homework (by due
  date, replaces the Homework Tracker), Flashcards (Notion decks;
  **FSRS-5 spaced repetition is the default mode** — due cards
  only, Again/Hard/Good/Easy ratings with interval previews,
  per-card stability/difficulty/due-date state persisted to SD
  `/fsrs.json` with NVS fallback, due counts on the Home tile and
  deck picker, daily goal counter; Shuffle / In Order rounds with
  Got it / Still learning still available), **ambient desk mode**
  (opt-in Rekadeck-style screen from Flashcards: one due card
  always showing, tap to reveal, rate, next due card appears;
  exit via Exit button / Home circle / nav; no auto timeout),
  Habits (Scripture /
  Workout / Run / Read, week grid + streaks)
- Weather app (separate, current + 5-day forecast)
- Capture: on-screen QWERTY keyboard, notes queue for Notion sync
- Settings: general Settings app + per-app settings; Control Center
  (drag down from top right)
- Reader: TXT books from the SD card, page + endless Scroll modes,
  font size from Settings, page % + time left, progress saved per
  book, WiFi book download to SD (streamed, 4 KB chunks), and
  **Upload books**: upload your own .epub/.txt/.pdf from
  phone/laptop over local WiFi (known network, else the
  EINK-UPLOAD AP) straight to `/books` on the card — scan the QR
  code on the Upload screen to open the page, then drag-and-drop
  (multiple files, sequential, progress per file) or tap to
  choose; list + delete on the web page; server runs only while
  the Upload screen is open, Reader re-scans on exit (no reboot).
  Real covers (chosen picture per book / for the next upload,
  preview + remove on the page; embedded EPUB JPEG covers via
  TJpg_Decoder and PNG covers via PNGdec decoded on-device and
  cached in `/books/.covers/`; interlaced/16-bit PNG keeps the
  placeholder), font families (Sans/Serif/Mono, width-wrapped),
  a dyslexia-friendly Aa preset + reading ruler, and
  **backup/restore** ZIP download + validated two-step restore
  on the same PIN-protected page (see sections above).
  A random 4-digit PIN shown on the Upload screen (new each
  session) must be entered once on the page; upload/list/delete
  without it are refused (403, nothing written/deleted), 10 wrong
  tries pause PIN checks for 30 s.
  PDF books open as extracted text (cached in `/books/.cache/`),
  paginated like TXT/EPUB; scanned PDFs show a clear no-text
  message, encrypted PDFs are refused. Apple-Books-style library:
  Continue Reading, cover/list views, sort/filter/shelves/status,
  reading goal + streak, contents, bookmarks, paragraph
  highlights + notes with .txt export, in-book search, offline
  dictionary + saved words, Appearance (Aa) themes/spacing/
  margins/justification — see "Reader — Apple Books-style
  library" above for honest limits
- General timer: presets 5/15/25/45 + custom, on done the screen
  flashes 1 second and displays "Timer Done"
- Spotify remote: Now Playing + queue display, play/pause/skip/volume
  commands POSTed to the hosted relay
- All 9 games with save-on-exit: Chess (full legal moves incl.
  castling + en passant, vs-device AI), Sudoku (3 puzzles),
  Solitaire (Klondike), Minesweeper, 2048, Blackjack, Trail West
  (mini Oregon Trail), Pixel Pet (Tamagotchi), Poker (Texas Hold'em)
- Power sleep: power button sleeps to the photo + time/date screen,
  no auto timeout. Photo = `/sleep-photo.raw` on the TF card
  (540x960 4bpp, 16-grey FS dither, made by
  `tools/make_sleep_photo.py` into `data/sleep-photo.raw`),
  full-bleed with time/date overlay; drawn placeholder +
  instructions when the file/card is absent
- Software update (Settings): installed-version display, manifest
  check at `HOSTED_BASE_URL/firmware/version.json`, WiFi OTA
  install into the inactive slot with progress + sha256
  verification (mbedtls on the device build), reboot on success,
  clear non-bricking failures. Needs the real `HOSTED_BASE_URL`
  and a published manifest + `.bin` to do anything; first
  OTA-capable flash is by cable
- Home circle: Home. Function button: warm backlight on/off.
- Battery: warn at 20%

TODO (not implemented — see `docs/DESIGN.md`):

- **First flash + hardware test**: both envs compile (see
  above; epdiy pinned to 2.0.0). Flash `esp32-s3-lite` by cable
  (this is also the first OTA-capable flash) and pass the
  BOOT-held test pattern. Unverified
  until then: epdiy API names, panel rotation (`EINK_ROTATION`
  in `src/config.h` — flip if upside down), GT911 coordinate
  orientation/Home-circle reporting, PCA9535 button polarity,
  I2C bus sharing between epdiy and Arduino Wire.
- **Spotify relay server**: an endpoint at `HOSTED_BASE_URL/spotify-cmd`
  that accepts the device's POST and drives Spotify. Without it,
  commands are sent but nothing acts on them (the screen still shows
  Now Playing + queue from the hosted JSON).
- **Flashcard-ratings sync server**: an endpoint at
  `HOSTED_BASE_URL/flashcard-ratings` that accepts the FSRS states +
  review log POSTed on the morning fetch. Without it, ratings live
  only on-device (SD `/fsrs.json` / NVS) — scheduling is unaffected.
  FSRS notes: default FSRS-5 parameters, 90% desired retention, no
  per-user parameter optimisation yet; scheduling is day-granularity
  (Again = relearn today, not Anki-style minute steps); a card is
  identified by deck + front text, so editing a front in Notion
  starts that card over.
- **EPUB**: STORED and DEFLATED (method 8) entries open — deflated
  entries stream through `src/inflate.*` (bounded ~40 KB buffers +
  window, 16 MB cap per entry). Chapter XHTML is stripped to plain
  text (no images/CSS); the whole book's text is held in RAM once
  open, as with TXT. Other ZIP compression methods show "This EPUB
  uses compression this build cannot open — convert to TXT".
- **Time**: PCF8563 is read at boot and every 30 s; setting it
  (NTP after WiFi) is still TODO — until set, hosted
  `generated_at` is the fallback.
- **Power**: real deep sleep (`esp_deep_sleep_start`), wake on power
  button / touch.
- **Sleep photo on card**: `data/sleep-photo.raw` is generated
  (gitignored — do not commit the personal photo); copy it to the
  TF card root as `/sleep-photo.raw`. Placeholder shows until
  then.
- **OTA publishing**: set the real `HOSTED_BASE_URL` in
  `src/config.h` and publish `firmware/version.json` + the
  `.bin` (with sha256) on the hosted page; bump
  `FIRMWARE_VERSION` per release. Untested end-to-end until the
  hosted page exists and a device is flashed.
- **Solitaire**: cards cannot be moved back out of a foundation onto
  the tableau. **Chess**: promotion is always to queen. **Poker**:
  the CPU only acts in response to the player (no independent
  CPU-first betting round post-flop beyond a 25% check-raise).

Do not treat this firmware as install-ready until the
esp32-s3-lite build compiles against real epdiy and the test
pattern + touch pass on the real Lite.
