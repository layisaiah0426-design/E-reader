# E-ink Display Firmware

Arduino firmware for Isaiah's LILYGO T5 E-Paper S3 Pro Lite e-ink
device. The app layer is implemented — Calendar, Digest, News,
Homework, Flashcards, Habits, Weather, Capture, Settings, Control
Center, Spotify remote, all 9 games, Reader (TXT + EPUB incl. deflated
entries + PDF text extraction),
upload-your-own-books over local WiFi, and hotspot WiFi setup.

**Hardware bring-up (2026-12-19):** the Lite shares the Pro
schematic (TPS65185 + PCA9535 + BQ25896/BQ27220 + GT911 + PCF8563,
LoRa/GPS not fitted) — it is not the basic T5-4.7 S3, and the Lite
wiki pin table copied from that board does not apply. The
ED047TC1 is a parallel-bus panel, so GxEPD2 (SPI) was removed;
display refresh now goes through **epdiy** (`epd_board_v7`) in
`src/hw.*`, with real framebuffer rendering in `src/ui.*`, GT911
touch, PCA9535 function button, BQ27220 battery, PCF8563 clock,
board-pin SD, and BL_EN backlight PWM. The device build is the
`esp32-s3-lite` PlatformIO env (see Flashing). It has **not yet
been compiled against epdiy or tested on hardware** — the first
device build needs internet to fetch the pinned platform + epdiy.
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

### Arduino IDE

1. Install the ESP32 board package (Espressif).
2. Select board **ESP32S3 Dev Module**, USB CDC On Boot: Enabled.
3. Install libraries: `ArduinoJson` and epdiy
   (https://github.com/vroland/epdiy), and define `EINK_USE_EPDIY=1`.
   Use Arduino-ESP32 core **2.0.14** (official Pro/Lite repo version).
   The basic T5 board's v2.0.5–v2.0.15 rule is for that other board.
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
4. Add your own books: Reader -> **Upload books** (below), copy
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
   up by itself).
4. **Drop your own .epub / .txt / .pdf files onto the page**, or
   tap to choose them — several at once is fine, they upload one
   after another with a progress bar each (a plain form remains
   for browsers without JavaScript). Other file types are
   rejected. Files stream to the card (64 MB cap each); a name
   that already exists is kept as `name-1`, `name-2`, etc. instead
   of overwriting. The page shows success/failure per file, lists
   the books on the card, and can delete them.
5. Tap **Exit** on the device (or the Home circle). The upload page
   stops, and the Reader re-scans `/books` — new books are in the
   list, no reboot needed.

Notes: the upload page only runs while the Upload screen is open;
while it is open, anyone on the same WiFi (or in range of the open
EINK-UPLOAD hotspot) could open it, so exit when done. Copying
files directly onto the TF card in `/books` also works. EPUB
(including the usual compressed/deflated entries), TXT and PDF all
open in the Reader. PDF support is best-effort **text extraction**
on the device (FlateDecode content streams, Tj/TJ text): normal
text PDFs read like a TXT book, with the extracted text cached in
`/books/.cache/` so re-opening is fast. Scanned / image-only PDFs
have no text to extract and show a clear message instead of blank
pages; PDFs with custom-encoded fonts may extract garbled text;
encrypted / password-protected PDFs are refused (no decryption).

## Reader — Apple Books-style library

The Reader aims for the Apple Books feature set that e-ink hardware
allows:

- **Library**: Continue Reading card (progress bar, % + estimated
  minutes left), reading-goal header (minutes today vs goal, pages
  today, streak days), list view or cover-grid view. Covers are
  grayscale placeholders with title initials — embedded EPUB cover
  *metadata* is detected, but cover images are not decoded.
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
- **Appearance**: font size, line spacing, margins, justification,
  theme (white / light grey / dark inverted), page-turn flash,
  page or endless-scroll mode, reading goal — persisted, applied
  live, also in Reader per-app settings.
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
                             (QR code on screen, drag-and-drop page)
    qr_code.h / .c           vendored QR encoder (ricmoo, MIT)
    wifi_setup.h / .cpp      hotspot setup web page (first boot)
  docs/
    DESIGN.md                full locked design list
  data/
    sleep-photo.jpg          (add later) Isaiah + Shelby snow photo,
                             540x960, 16-grey, for the off / picture-frame
                             screen — NOT included in this repo
```

## Status — what is implemented vs TODO

**Compiles: default env YES; device env not yet.** `pio run`
(esp32-s3, no epdiy) succeeds 2026-12-19 after the hardware
bring-up: `firmware.bin` 1,578,352 bytes; RAM 17.4%
(56,944 / 327,680), Flash 23.5% (1,540,902 / 6,553,600,
default_16MB partitions). The epdiy branch of `src/hw.cpp` was
syntax-checked against a stub header (only the epd_* symbols are
undefined at link). The real device build,
`pio run -e esp32-s3-lite`, still needs its first run on a machine
with internet: it downloads espressif32 6.5.0 (Arduino core
2.0.14) + epdiy from GitHub. Until that build + a flash + the
BOOT-held test pattern pass on the real Lite, this is **not
verified install-ready**.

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
  no auto timeout
- Home circle: Home. Function button: warm backlight on/off.
- Battery: warn at 20%

TODO (not implemented — see `docs/DESIGN.md`):

- **First device build + flash**: run `pio run -e esp32-s3-lite`
  with internet (fetches platform + epdiy), fix any epdiy API
  drift, flash, and pass the BOOT-held test pattern. Unverified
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
- **Sleep photo**: real `data/sleep-photo.jpg` (add the photo file;
  do not commit personal photos unless you mean to).
- **Solitaire**: cards cannot be moved back out of a foundation onto
  the tableau. **Chess**: promotion is always to queen. **Poker**:
  the CPU only acts in response to the player (no independent
  CPU-first betting round post-flop beyond a 25% check-raise).

Do not treat this firmware as install-ready until the
esp32-s3-lite build compiles against real epdiy and the test
pattern + touch pass on the real Lite.
