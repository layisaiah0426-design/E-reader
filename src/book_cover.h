#pragma once
//
// book_cover.h — real book covers for the Reader library.
//
// A cover is one raw file on the TF card:
//   /books/.covers/<book-stem>.raw
// 180x270, 4bpp, row-major, high nibble = left pixel,
// grey 0 (black) .. 15 (white), exactly 24300 bytes
// (see src/cover_logic.h for the shared format + pure math).
//
// Covers come from, in order of who wins:
//   1. A picture Isaiah chooses on the Upload books page
//      (browser centre-crops/resizes/dithers it to the format
//      above and POSTs the raw bytes — see book_upload.cpp).
//   2. The EPUB's embedded cover image, extracted + decoded
//      on-device the first time the book is listed/opened and
//      cached as the same .raw. JPEG (TJpg_Decoder) and PNG
//      (PNGdec; greyscale/RGB/RGBA/palette, alpha over white)
//      decode on-device; interlaced or 16-bit PNGs and other
//      formats keep the placeholder until a picture is chosen.
//      PDF first-page
//      covers are not rendered (no PDF rasteriser) — choose a
//      picture for PDFs.
//   3. The grayscale initials placeholder (reader.cpp).
//
// Removing a cover writes a <stem>.none marker so an embedded
// EPUB cover is not silently re-extracted after Isaiah removed
// it; choosing a picture clears the marker. A failed embedded
// extraction also writes the marker so listing the library does
// not retry a broken cover every time.
//

#include <Arduino.h>
#include <stddef.h>
#include <stdint.h>

namespace eink {

// "/books/.covers/<stem>.raw" for a book filename (basename).
String coverPathForBook(const String &bookFilename);
String coverNonePathForBook(const String &bookFilename);

// True if a valid-size cover file exists for this book.
bool coverExists(const String &bookFilename);
// True if extraction/removal marker says "no cover, don't retry".
bool coverMarkedNone(const String &bookFilename);
void coverMarkNone(const String &bookFilename);

// Validate exact size and save raw cover bytes (temp + rename,
// clears any .none marker). False on wrong size / no SD / IO error.
bool coverSaveRaw(const String &bookFilename, const uint8_t *data,
                  size_t len);

// Remove the cover and mark none (placeholder from now on, no
// embedded re-extraction). Also used when a book is deleted
// (coverDeleteFiles removes cover + marker, no new marker).
bool coverRemove(const String &bookFilename);
void coverDeleteFiles(const String &bookFilename);

// Draw the cover scaled (nearest-neighbour) into x/y/w/h with a
// border. False = no/invalid cover; caller draws the placeholder.
bool coverDraw(int16_t x, int16_t y, int16_t w, int16_t h,
               const String &bookFilename);

// Decode an embedded cover image (JPEG or PNG) centre-cropped,
// dithered to 16 greys, and cache it as the book's .raw. False
// for other formats, interlaced/16-bit PNG, corrupt data, or
// oversize images — caller marks
// none and the placeholder / chosen-picture path still works.
bool coverSaveFromImage(const String &bookFilename, const uint8_t *data,
                        size_t len);

}  // namespace eink
