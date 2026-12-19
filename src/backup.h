#pragma once
//
// backup.h — device backup / restore as a single ZIP file
// (stored entries, see backup_logic.h), served from the
// PIN-protected Upload books page (book_upload.cpp).
//
// A backup contains, by default (no book files):
//   manifest.json            format/version/counts
//   data/settings.json       all Settings
//   data/library.json        library meta, shelves, saved words,
//                            reading stats, Continue Reading
//   data/annotations/*.json  bookmarks + highlights per book
//   data/progress.json       per-book reading progress (NVS keys)
//   data/fsrs.json           flashcard scheduling state + log
//   data/habits.json         habit check-offs by date
//   data/captures.json       queued Capture notes
// With "include books + covers" it also contains:
//   books/<file>.epub|.txt|.pdf
//   covers/<stem>.raw|.none
//
// Restore validates the whole archive first (ZIP structure,
// CRC32 of every entry, manifest format/version, entry-name
// whitelist, JSON parses) and only then applies: SD files are
// staged under /books/.restore-tmp and renamed into place, NVS
// values written last. A bad file changes nothing.
//

#include <Arduino.h>
#include <functional>
#include <vector>

namespace eink {

struct BackupSummary {
  int files = 0;
  int books = 0;
  int covers = 0;
  int annotations = 0;
  bool includesBooks = false;
  uint32_t totalBytes = 0;  // sum of entry sizes (uncompressed)
  String describe() const;  // one-line human summary
};

struct BackupEntry {
  String zipName;
  String sdPath;   // source file on SD (when memData is empty)
  String memData;  // in-memory content (small JSON entries)
  uint32_t size = 0;
  uint32_t crc = 0;
};

// Build the entry list for a backup, computing sizes + CRCs
// (reads SD files once). False + err when SD is unavailable.
bool backupBuildPlan(bool includeBooks, std::vector<BackupEntry> &plan,
                     BackupSummary &summary, String &err);

// Total ZIP byte count for a plan (for Content-Length).
uint32_t backupZipSize(const std::vector<BackupEntry> &plan);

// Stream the ZIP through sink (return false from sink to abort).
bool backupStream(const std::vector<BackupEntry> &plan,
                  const std::function<bool(const uint8_t *, size_t)> &sink,
                  String &err);

// Validate a restore file already saved on SD. Fills summary.
// Nothing is applied.
bool backupValidateFile(const String &path, BackupSummary &summary,
                        String &err);

// Apply a previously validated restore file. Re-validates first,
// so calling this directly is also safe.
bool backupApplyFile(const String &path, BackupSummary &summary,
                     String &err);

}  // namespace eink
