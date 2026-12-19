# Locked Design — E-ink Display (Dec 8, 2026)

This is the design the firmware in this repo is built to. It was locked
in conversation with Isaiah on Dec 8, 2026. Do not change a locked item
without asking him first.

## Hardware

- LILYGO T5 E-Paper S3 Pro Lite [K273], $71.31, ordered Dec 6, 2026.
  Shipped Dec 8, 2026 via Yun Express, tracking YT2634201400339796,
  to Las Vegas (5320 W Cool Dawn Ct). Total $83.66 + $0.84 fee.
- ESP32-S3-WROOM-1, 16 MB flash / 8 MB PSRAM, WiFi + BLE 5.
- 4.7" ED047TC1 e-paper, 540 x 960, 16 grey levels, GT911 touch.
- 1500 mAh battery, MagSafe + USB-C charging, TF/microSD slot.
- Warm-toned backlight, anti-glare glass, metal body.
- No GPS, no LoRa on the Lite.
- Buttons: RST, BOOT (GPIO 0 / io0), io21. Capacitive Home circle
  below the screen. Side power button.
- E-ink refresh: full refresh every few page turns (partial refresh
  for a long time leaves ghosting / can cause irreversible damage).
  ~0.5–1 s per refresh.

## Framework

- Plain Arduino (LilyGo-EPD47 / GxEPD2 style). Isaiah does not want to
  touch the code now; Arduino was picked as easiest for the builder,
  and for Isaiah to learn later if he wants.

## Data — how it gets data

- **Hosted page the assistant updates.** The device fetches one JSON
  file over WiFi. No Canvas / Google / Spotify / Ground News logins or
  tokens on the device.
- Fetch: **each morning + tap Refresh**.
- Refresh opens a **checkbox picker**: Digest, Calendar, Homework,
  News, Flashcards, Reader — each with last-updated time. Tick what
  you want, hit Update, fetch just those. Select all / Clear.
- Morning fetch gets everything.

## WiFi

- First-time setup: **hotspot on the phone** — device makes its own
  WiFi, join it on the phone, type the home WiFi there.
- Remembers **both** Las Vegas home WiFi and Rexburg apartment WiFi,
  connects to whichever it sees.
- Campus WiFi usually needs a login page the device cannot do — on
  campus it keeps the last download and updates back on apartment
  WiFi or a phone hotspot.

## Power / sleep / off screen

- Power button: off shows the **Isaiah + Shelby snow photo** (full
  bleed, 540x960, 16 grey) **+ time/date** on top, as a picture frame.
- **No auto timeout** to the photo. If he is reading a book and leaves
  and comes back the next day, it is still on the book — e-ink holds
  the image with no power.
- Tap / Power wakes from the photo.
- Photo file (added Dec 19, 2026): `/sleep-photo.raw` on the TF
  card — raw 540x960 4bpp (259,200 bytes, high nibble = left
  pixel, 0 = black, 15 = white), Floyd-Steinberg dithered to the
  16 grey levels by `tools/make_sleep_photo.py` from the original
  snow photo, written to `data/sleep-photo.raw` for copying to
  the card root. Deliberately **not embedded** in the firmware
  (no 259 KB generated header, personal photo stays out of the
  repo, swappable without reflashing). Missing/wrong-size file
  or no card = drawn placeholder (grey hills + sun) with copy
  instructions, still with time/date. `data/sleep-photo.raw` is
  gitignored.

## Buttons

- Power: off to photo, wake.
- Home circle (capacitive, below screen): Home.
- io21 button: **warm backlight on/off**.
- RST: reset only (if it freezes). BOOT / io0: flashing code only.
  Neither is a daily button.

## Home screen

- iPhone-style status bar on top: time, battery, WiFi.
- Then **tiles only**, 2 big columns, no next-class / next-homework
  preview.
- Order (locked, keep): Digest, Calendar, Homework, Reader, Timer,
  Spotify, News, Games, Flashcards, Habits, Weather, Capture, Settings.

## Control Center

- Drag down from the **top right**, like Apple: WiFi, backlight,
  Refresh, battery.

## Settings

- General **Settings app** + **per-app settings** inside each app.
- Lots of easy custom options: font size, backlight, refresh, reading
  mode, timer presets, home order — all just taps, no code.
- **Software update** row (added Dec 19, 2026) shows the installed
  version and opens the OTA screen — see Software updates below.

## Software updates (OTA)

- Added Dec 19, 2026. **Settings -> Software update**: shows the
  installed `FIRMWARE_VERSION` (`src/config.h`, 1.0.0), tap
  **Check for updates** fetches `HOSTED_BASE_URL/firmware/version.json`
  (`{"version","url","notes","sha256"?}`; `url` may be relative
  to the hosted base). Newer version = shown with notes + an
  **Install update** button; nothing downloads without that tap.
- Install streams the `.bin` over WiFi into the **inactive OTA
  app slot** (ESP32 `Update` library) with on-screen progress,
  verifies **sha256 via mbedtls** when the manifest provides it
  (before the slot is marked bootable), then reboots. The
  running firmware is never overwritten: bad/truncated/
  wrong-type/checksum-mismatch downloads abort with a clear
  error and the old firmware keeps booting — never bricked by a
  bad download. First byte must be the ESP32 image magic (0xE9).
- Partitions: `default_16MB.csv` already provides otadata + two
  6.25 MB OTA slots, so no custom table. **First OTA-capable
  flash must be by USB cable**; WiFi updates work after that.
  `.bin` must fit one 6.25 MB slot (current build ~1.6 MB).
- Honest limits: HTTPS certificates are not pinned/verified
  (Arduino HTTPClient default, same as hosted JSON), so sha256
  proves the `.bin` matches the manifest, not the publisher —
  the hosted page is trusted infrastructure. Until
  `HOSTED_BASE_URL` is real (still the example.com placeholder),
  the check screen says so. Newer Arduino cores no longer export
  `mbedtls/sha256.h` to sketches, so `src/ota_update.cpp` falls
  back to a small FIPS 180-4 implementation there; the device
  build (core 2.0.14) uses mbedtls.

## Morning Digest

- Order: **Classes, then Homework, then News**.

## Calendar

- Looks like the **Google Calendar app**, with all that has:
  Day / Week / Month, week strip on top, hourly timeline, classes /
  work / other events as time blocks sized by real start/end, classes
  solid black, work hatched, other outlined, NOW line on today.
- **Clickable events** — tap an event for its details.
- Tap a class event = **before-class recap** (key points from last
  lecture, from Notion / Granola notes).

## Homework

- Listed **by due date** (earliest first).
- **Replaces the Homework Tracker** — one place for homework, on the
  device, no separate tracker.

## Reader

- Books live on the **TF card** in `/books/`.
- **Upload your own books** (added Dec 19, 2026): Reader book list
  -> **Upload books** (also a Settings / Reader per-app settings
  row). The device serves a plain local web page itself — on known
  WiFi if a saved network is in range, otherwise its own open
  **EINK-UPLOAD** AP with captive DNS. The Upload screen shows a
  **QR code encoding the exact upload URL** (`http://<device-IP>/`
  or `http://192.168.4.1/`) — scan it with the phone camera to
  open the page; in AP mode join EINK-UPLOAD WiFi first, then
  scan. URL + instructions also shown as text; QR failure falls
  back to text-only. The page takes your own **.epub/.txt/.pdf**
  files by **drag-and-drop** (tap = picker on a phone; several
  files upload sequentially with progress per file; plain form
  fallback without JavaScript). Other types rejected, filename
  sanitised, no path traversal, 64 MB cap, streamed in chunks to
  the card and renamed into `/books/` (existing names kept as
  `name-1`, `name-2`, ...). The page lists books on the card with
  Delete. No SD card = clear on-screen message, no server. Exit
  button / Home circle / nav Back stops the server (and AP) and
  returns to the Reader, which re-scans `/books/` — no reboot.
  The page only runs while the Upload screen is open; anyone on
  the same WiFi could reach it meanwhile, so exit when done.
  Direct TF-card copy into `/books/` also works.
- **PDF books**: best-effort on-device text extraction
  (`src/pdf_text.*`) — FlateDecode content streams inflated via
  `src/inflate.*`, Tj/TJ/'/" text pulled out, paginated exactly
  like TXT/EPUB (tap/swipe/scroll/font/%/time-left). Extracted
  text cached in `/books/.cache/<name>.txt` (validated against
  PDF size) for fast re-open. Honest limits: scanned/image PDFs
  extract no text and show a clear message, custom-encoded fonts
  may garble, encrypted PDFs are detected (`/Encrypt`) and
  refused — no decryption / DRM stripping.
- Hosted books still work too: send the book file to the assistant,
  it is hosted, the device downloads it over WiFi to the SD card on
  the next Refresh.
- Page mode: **tap right = next, tap left = back, swipe works**.
- **Endless Scroll mode**: tap / swipe up and down moves a couple of
  lines, no full page turns.
- **Font size + font family changeable in Settings / Aa**:
  Sans (classic 5x7), Serif, Mono. Serif/Mono are proportional
  DejaVu-derived bitmaps (`tools/make_reader_fonts.py` ->
  `src/reader_fonts.h`, Bitstream Vera license notice in the
  header; ASCII + Latin-1 + common punctuation). Lines wrap to
  real pixel widths per family; switching keeps your place;
  dyslexia preset works in every family.
- Bottom of the page shows **page % + time left** (in chapter/book).
- **Apple Books-style library** (added Dec 19, 2026): Continue
  Reading card, reading-goal header (minutes/pages today, streak),
  list or cover-grid view with real covers (chosen picture on
  the Upload page > embedded EPUB JPEG/PNG cover decoded/cached
  in /books/.covers/ as 180x270 4bpp > initials placeholder;
  interlaced/16-bit PNG and PDF first pages not
  decoded/rendered — choose a picture for those),
  sort title /
  recently opened / recently added, filter All / Reading /
  Finished / Want to Read, user shelves, per-book status
  (auto-Finished at the end). Metadata in `/books/.library.json`,
  annotations in `/books/.annotations/` (NVS fallback).
- **Book menu** (tap middle of page): Contents (EPUB NCX/nav,
  else chapters/headings/even sections), multiple bookmarks,
  paragraph highlights + optional notes with `.txt` export,
  in-book search with snippets + prev/next, word lookup from a
  small built-in offline dictionary (original definitions) +
  saved-words list, Appearance (Aa: font size, font family
  Sans/Serif/Mono, line spacing,
  margins, justification, white/grey/dark theme, page-turn
  flash, page/scroll, goal, dyslexia-friendly preset — wider
  letter/word spacing, bold glyphs, wide line spacing/
  margins, left-aligned — plus reading ruler moved line-by-line
  with left/right taps, page turn at page edges), book details,
  library.
- **Backup / restore** (Upload page, PIN-gated; Settings ->
  Backup / restore opens that page): download one ZIP (stored
  entries) with library/shelves/saved words/stats, annotations,
  progress, settings, FSRS state, habits, captures — books +
  covers only with the include-books tick. Restore is two-step:
  upload -> whole-archive validation (CRC, manifest version,
  entry whitelist, JSON) + summary -> Apply; staging + rename,
  NVS last, bad file changes nothing. No WiFi passwords in the
  backup; ZIP is not encrypted.
- Not possible / not faked: book store, audiobooks (no speaker),
  colour covers/highlights, cloud sync, precise text selection
  (whole-paragraph highlights only), full dictionary.

## Spotify

- Remote only — phone still plays the music, device controls it.
- **Now Playing + queue only.** No playlists (that was tried, then
  scratched).
- Shows track, play/pause, skip, volume.

## News

- Ground News **Last 24** recap, updated daily.
- **Headlines + a 1-line summary** per story — enough to decide in
  2 seconds if it is worth reading on the phone.
- Tap a headline to mark **★ PHONE** (read further on phone).
- Ground News has no public API — the assistant pulls the headlines
  and puts them on the hosted page.

## Timer (was Focus Timer)

- **General timer**, not just Pomodoro.
- Presets **5, 15, 25, 45 minutes + custom minutes**.
- When done: screen **flashes for 1 second** and displays
  **"Timer Done"**. No speaker, so visual only.

## Flashcards

- Decks **from Notion, per class** (e.g. PHIL 110 vocab, PH 101
  radioactivity, REL 351 atheism & humanism).
- **FSRS spaced repetition is the default mode** (added Dec 15,
  2026, inspired by the Rekadeck — see Ambient desk mode below).
  FSRS-5, published default parameters, 90% desired retention,
  implemented in `src/fsrs.*`. Due cards only, most overdue first;
  tap to reveal, then rate **Again / Hard / Good / Easy** — each
  button shows the interval that rating would give. Again =
  relearn today (stays in today's queue), Hard/Good/Easy schedule
  days out from the card's stability/difficulty and how long it
  has actually been since the last review. Per-card state
  (stability, difficulty, due date, last review, reps, lapses)
  persists on the SD card (`/fsrs.json`, NVS fallback); ratings
  are logged and POSTed to the hosted page on the morning fetch
  (server side TODO, like the Spotify relay).
- **Shuffle and In Order options** still available (mode cycle in
  the app and in Settings): tap to flip, Got it drops a card,
  Still learning recycles it, with memory tricks.
- Due counts on the Home tile, the deck picker (per deck), and
  the card view; **daily goal** (default 20 cards/day, changeable
  in Settings) with a reviewed-today counter.

## Ambient desk mode

- Added Dec 15, 2026 after Isaiah watched "My Phone Ruined
  Studying, So I Built This" (Kaleab Afework's Rekadeck, a
  single-purpose desk e-ink flashcard device) and said yes to
  borrowing the idea. Ours stays a **multi-app device** — ambient
  is one opt-in screen, not the whole device.
- **One due flashcard question showing persistently** (e-ink
  holds it with no power), tap to reveal the answer, rate
  Again / Hard / Good / Easy, next due card appears automatically.
  Zero-startup: no deck selection each time — next due card
  across all decks, or one chosen deck (set in the Flashcards
  picker; Settings can reset it to all decks).
- Small counter on screen: due count + reviewed today vs the
  daily goal (default 20 — the Rekadeck's "20 otherwise-missed
  cards a day" idea).
- Entered from the **Ambient button in Flashcards**. Exit via the
  on-screen Exit button, the Home circle, or bottom-nav Back/Home.
- **No auto timeout** (locked rule still stands): ambient is
  opt-in, the card stays until tapped, and the power button
  still sleeps to the Shelby photo + time/date.
- Partial refresh per card transition, full refresh every 4
  redraws to clear ghosting (existing discipline).
- When nothing is due: "All caught up" + goal counter, with a
  Study ahead option (earliest-due card first).

## Habits

- Habits: **Scripture, Workout, Run, Read**.
- Today checklist + Mon–Sun week grid + streaks.

## Games

- Games app: tap it, pick from 9 playable, turn-based games:
  **Chess** (vs device), **Sudoku**, **Solitaire**, **Minesweeper**,
  **2048**, **Blackjack**, **Trail West** (mini Oregon Trail — buy
  supplies, travel, hunt, river crossings, random events),
  **Pixel Pet** (Tamagotchi-style pixel pet — feed, play, clean,
  stats drift over time), **Poker** (Texas Hold'em vs computer).
- **Save progress** when leaving a game, pick up where you left off.

## Weather

- **Separate Weather app** (not just on Digest).

## Capture (one-tap capture)

- **Type a short note** on the device (on-screen keyboard, slow,
  fine for short notes).
- Syncs to **Notion later** — no phone needed at capture time.

## Battery

- Warn at **20%**.

## Why this device exists

- Isaiah wants to **use his phone less**. The more things this
  replaces, the better: alarm, timer, calendar, notes, to-do,
  weather, news, reader, music controls, flashcards, habit tracker,
  calculator, games, photo frame. It cannot replace calls, texts,
  maps, or camera — which is kind of the point.

## Hosted JSON — extra sections (added with the firmware)

- `weather`: location, condition, temp/high/low, humidity, wind,
  updated_at, 5-day forecast — feeds the separate Weather app.
- `spotify`: playing, track, position, volume, queue — feeds the
  Spotify remote. Commands go back via POST to
  `HOSTED_BASE_URL/spotify-cmd`; the server side of that relay is
  still TODO.
- Flashcard ratings go back via POST to
  `HOSTED_BASE_URL/flashcard-ratings` (card states + review log,
  `src/fsrs.*`); the server side of that sync is still TODO, same
  as the Spotify relay. Ratings are safe on-device meanwhile.
- EPUB: STORED and DEFLATED entries open (streaming inflater in
  `src/inflate.*`); other ZIP methods show a "convert to TXT"
  message. TXT always works.

## What is NOT in v1

- Clock app (removed — not necessary), separate Schedule screen
  (merged into Calendar), Capture tile on home was removed and then
  re-added as its own app above — see the locked Home order.
- Smart home controller (possible later, software only, no extra
  hardware — he has no smart home devices now).
- GPS / LoRa (not on the Lite).
