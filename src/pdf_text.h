#pragma once
//
// pdf_text.h — best-effort PDF text extraction for the Reader.
//
// What this is: a small, memory-bounded extractor that finds the
// content streams in a PDF, inflates FlateDecode streams with the
// existing inflater (src/inflate.*), and pulls the text out of the
// text-showing operators (Tj, TJ, ' and "). That covers the common
// case: a normal text PDF (book, article, notes) whose fonts use
// WinAnsi/ASCII-ish encoding.
//
// What this is NOT: a PDF renderer. Honest limits, also documented
// in README.md / docs/DESIGN.md:
//   * Scanned / image-only PDFs have no text to extract — the
//     Reader shows a clear "no extractable text" message instead
//     of blank pages.
//   * PDFs whose fonts use custom encodings without a usable
//     ToUnicode map may extract garbled or missing text. (We do
//     not parse CMaps.)
//   * Images, layout, columns and fonts are ignored; text comes
//     out in content-stream order with line breaks from Td/TD/T*
//     and ET. Multi-column pages may interleave.
//   * Encrypted PDFs (/Encrypt) are detected and refused with a
//     clear message. No decryption / DRM stripping is attempted.
//   * Object streams and xref streams are skipped; page content
//     streams in ordinary PDFs are plain streams, so this is fine
//     in practice.
//
// No Arduino dependency: file access and text output go through
// callbacks, so this compiles and is testable on a host machine
// too (same pattern as inflate.h). Memory use is bounded: the file
// is scanned in chunks, one content stream is buffered at a time
// (capped), and total extracted text is capped by the caller.
//

#include <stddef.h>
#include <stdint.h>

namespace eink {

enum class PdfResult {
  OK,         // text extracted (see outTextBytes)
  NO_TEXT,    // valid PDF, but little/no extractable text (scan?)
  ENCRYPTED,  // /Encrypt present — refused, no decryption attempted
  NOT_PDF,    // no %PDF- header
  ERROR,      // read error / nothing parseable
};

// Random-access file reader. readAt(): fill buf with up to len
// bytes starting at offset, set got to the count (got may be less
// than len only at end of file). Return false on a hard read error.
struct PdfReader {
  bool (*readAt)(void *ctx, uint32_t offset, uint8_t *buf, size_t len,
                 size_t &got);
  void *ctx;
  uint32_t size = 0;  // total file size in bytes
};

// Extracted-text sink. write(): consume len bytes of UTF-8 text.
// Return false to abort extraction.
struct PdfTextSink {
  bool (*write)(void *ctx, const char *data, size_t len);
  void *ctx;
};

// Extract text from the PDF behind `reader`, writing UTF-8 to
// `sink`, stopping at maxTextBytes of extracted text (a truncation
// note is appended if the cap is hit and there was more). If
// outTextBytes is non-null it receives the number of text bytes
// written (excluding any truncation note).
PdfResult pdfExtractText(const PdfReader &reader, const PdfTextSink &sink,
                         uint32_t maxTextBytes,
                         uint32_t *outTextBytes = nullptr);

}  // namespace eink
