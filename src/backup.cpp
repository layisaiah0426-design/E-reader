// backup.cpp — see backup.h. ZIP stored entries via
// backup_logic.h; SD files stream in 4KB chunks both ways so
// book-sized entries never sit in RAM. Small JSON entries are
// held in memory (capped) for validation before restore applies.

#include "backup.h"

#include <ArduinoJson.h>
#include <FS.h>
#include <SD.h>

#include "backup_logic.h"
#include "config.h"
#include "store.h"

namespace eink {
namespace {

using namespace backupfeat;

const char *kManifestName = "manifest.json";
const char *kRestoreTmpDir = "/books/.restore-tmp";
const uint32_t kMaxBackupBytes = 512UL * 1024 * 1024;
const uint32_t kMaxJsonEntryBytes = 2UL * 1024 * 1024;
const int kMaxEntries = 4000;

bool endsWithCI(const String &s, const char *suffix) {
  int n = (int)strlen(suffix);
  if ((int)s.length() < n) return false;
  String tail = s.substring(s.length() - n);
  tail.toLowerCase();
  return tail == suffix;
}
String baseName(const String &path) {
  int slash = path.lastIndexOf('/');
  return slash >= 0 ? path.substring(slash + 1) : path;
}
String stemOf(const String &filename) {
  int dot = filename.lastIndexOf('.');
  return dot > 0 ? filename.substring(0, dot) : filename;
}
bool isBookName(const String &name) {
  return endsWithCI(name, ".epub") || endsWithCI(name, ".txt") ||
         endsWithCI(name, ".pdf");
}

// CRC + size of an SD file, streamed.
bool fileCrcSize(const String &path, uint32_t &size, uint32_t &crc) {
  File f = SD.open(path, FILE_READ);
  if (!f) return false;
  size = 0;
  crc = 0;
  uint8_t buf[4096];
  while (true) {
    int n = f.read(buf, sizeof(buf));
    if (n < 0) { f.close(); return false; }
    if (n == 0) break;
    crc = crc32(buf, (size_t)n, crc);
    size += (uint32_t)n;
  }
  f.close();
  return true;
}

String readSdText(const String &path) {
  File f = SD.open(path, FILE_READ);
  if (!f) return "";
  String raw = f.readString();
  f.close();
  return raw;
}

void addMemEntry(std::vector<BackupEntry> &plan, const String &zipName,
                 const String &data) {
  BackupEntry e;
  e.zipName = zipName;
  e.memData = data;
  e.size = data.length();
  e.crc = crc32((const uint8_t *)data.c_str(), data.length());
  plan.push_back(e);
}
bool addFileEntry(std::vector<BackupEntry> &plan, const String &zipName,
                  const String &sdPath) {
  BackupEntry e;
  e.zipName = zipName;
  e.sdPath = sdPath;
  if (!fileCrcSize(sdPath, e.size, e.crc)) return false;
  plan.push_back(e);
  return true;
}

// Names of files directly inside a directory (basenames only).
std::vector<String> listDir(const String &dirPath) {
  std::vector<String> names;
  File dir = SD.open(dirPath);
  if (!dir) return names;
  while (true) {
    File entry = dir.openNextFile();
    if (!entry) break;
    if (!entry.isDirectory()) names.push_back(baseName(entry.name()));
    entry.close();
  }
  dir.close();
  return names;
}

}  // namespace

String BackupSummary::describe() const {
  String s = String(files) + " files";
  if (includesBooks) s += ", " + String(books) + " books";
  if (covers > 0) s += ", " + String(covers) + " covers";
  s += ", " + String(annotations) + " annotated books";
  s += includesBooks ? " (books included)" : " (no book files)";
  return s;
}

bool backupBuildPlan(bool includeBooks, std::vector<BackupEntry> &plan,
                     BackupSummary &summary, String &err) {
  plan.clear();
  summary = BackupSummary();
  summary.includesBooks = includeBooks;
  if (!Store::refreshSd()) {
    err = "No SD card in the device.";
    return false;
  }

  // Data entries first (manifest is prepended at the end, once
  // counts are known).
  addMemEntry(plan, "data/settings.json",
              Store::settingsJson(Store::loadSettings()));

  String library = readSdText("/books/.library.json");
  if (library.length() == 0) library = Store::loadJson("readerlib", "");
  if (library.length() > 0) addMemEntry(plan, "data/library.json", library);

  for (const String &name : listDir("/books/.annotations")) {
    if (!endsWithCI(name, ".json")) continue;
    if (addFileEntry(plan, "data/annotations/" + name,
                     "/books/.annotations/" + name))
      summary.annotations++;
  }

  // Reading progress: NVS keys game_rp<hash> (see reader.cpp).
  {
    JsonDocument doc;
    JsonObject entries = doc["entries"].to<JsonObject>();
    for (auto &kv : Store::nvsStringEntries("game_rp"))
      entries[kv.first] = kv.second;
    String out;
    serializeJson(doc, out);
    addMemEntry(plan, "data/progress.json", out);
  }

  String fsrs = readSdText("/fsrs.json");
  if (fsrs.length() == 0) fsrs = Store::loadJson("fsrs", "");
  if (fsrs.length() > 0) addMemEntry(plan, "data/fsrs.json", fsrs);

  {
    JsonDocument doc;
    JsonObject days = doc["days"].to<JsonObject>();
    for (const auto &d : Store::habitDays()) days[d.date] = d.bits;
    String out;
    serializeJson(doc, out);
    addMemEntry(plan, "data/habits.json", out);
  }

  String captures = readSdText("/captures.json");
  if (captures.length() == 0) captures = Store::loadJson("captures", "");
  if (captures.length() > 0)
    addMemEntry(plan, "data/captures.json", captures);

  if (includeBooks) {
    for (const String &name : listDir(BOOKS_DIR)) {
      if (!isBookName(name)) continue;
      if (addFileEntry(plan, "books/" + name, String(BOOKS_DIR) + "/" + name))
        summary.books++;
    }
    for (const String &name : listDir("/books/.covers")) {
      if (!endsWithCI(name, ".raw") && !endsWithCI(name, ".none")) continue;
      if (addFileEntry(plan, "covers/" + name, "/books/.covers/" + name))
        summary.covers++;
    }
  }

  summary.files = (int)plan.size() + 1;  // + manifest
  for (const auto &e : plan) summary.totalBytes += e.size;

  JsonDocument manifest;
  manifest["format"] = "eink-backup";
  manifest["version"] = 1;
  manifest["includesBooks"] = includeBooks;
  manifest["files"] = summary.files;
  manifest["books"] = summary.books;
  manifest["covers"] = summary.covers;
  manifest["annotations"] = summary.annotations;
  String manifestJson;
  serializeJson(manifest, manifestJson);
  BackupEntry m;
  m.zipName = kManifestName;
  m.memData = manifestJson;
  m.size = manifestJson.length();
  m.crc = crc32((const uint8_t *)manifestJson.c_str(), m.size);
  summary.totalBytes += m.size;
  plan.insert(plan.begin(), m);
  return true;
}

uint32_t backupZipSize(const std::vector<BackupEntry> &plan) {
  uint64_t total = 22;  // end of central directory
  for (const auto &e : plan)
    total += 30 + e.zipName.length() + e.size + 46 + e.zipName.length();
  return total > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)total;
}

bool backupStream(const std::vector<BackupEntry> &plan,
                  const std::function<bool(const uint8_t *, size_t)> &sink,
                  String &err) {
  auto sendStr = [&](const std::string &s) {
    return sink((const uint8_t *)s.data(), s.size());
  };
  std::vector<uint32_t> offsets;
  uint32_t offset = 0;
  for (const auto &e : plan) {
    offsets.push_back(offset);
    std::string header = localHeader(
        std::string(e.zipName.c_str()), e.size, e.crc);
    if (!sendStr(header)) { err = "Connection dropped."; return false; }
    offset += header.size();
    if (e.sdPath.length() == 0) {
      if (e.memData.length() > 0 &&
          !sink((const uint8_t *)e.memData.c_str(), e.memData.length())) {
        err = "Connection dropped.";
        return false;
      }
      offset += e.size;
    } else {
      File f = SD.open(e.sdPath, FILE_READ);
      if (!f) { err = "Could not read " + e.sdPath; return false; }
      uint8_t buf[4096];
      uint32_t sent = 0;
      while (sent < e.size) {
        int want = (int)min<uint32_t>(sizeof(buf), e.size - sent);
        int n = f.read(buf, want);
        if (n <= 0 || !sink(buf, (size_t)n)) {
          f.close();
          err = n <= 0 ? "SD read failed mid-backup."
                       : "Connection dropped.";
          return false;
        }
        sent += (uint32_t)n;
      }
      f.close();
      offset += e.size;
    }
  }
  uint32_t centralOffset = offset;
  for (size_t i = 0; i < plan.size(); i++) {
    std::string header = centralHeader(
        std::string(plan[i].zipName.c_str()), plan[i].size, plan[i].crc,
        offsets[i]);
    if (!sendStr(header)) { err = "Connection dropped."; return false; }
    offset += header.size();
  }
  std::string end = endOfCentral((uint16_t)plan.size(),
                                 offset - centralOffset, centralOffset);
  if (!sendStr(end)) { err = "Connection dropped."; return false; }
  return true;
}

namespace {

// Whitelist: exact data paths, annotations/*.json, books/*.<book>,
// covers/*.(raw|none). Anything else rejects the whole restore.
bool isKnownEntry(const String &name) {
  if (name == kManifestName) return true;
  if (name == "data/settings.json" || name == "data/library.json" ||
      name == "data/progress.json" || name == "data/fsrs.json" ||
      name == "data/habits.json" || name == "data/captures.json")
    return true;
  if (name.startsWith("data/annotations/") && endsWithCI(name, ".json") &&
      name.indexOf('/', 17) < 0)
    return true;
  if (name.startsWith("books/") && name.indexOf('/', 6) < 0 &&
      isBookName(name.substring(6)))
    return true;
  if (name.startsWith("covers/") && name.indexOf('/', 7) < 0 &&
      (endsWithCI(name, ".raw") || endsWithCI(name, ".none")))
    return true;
  return false;
}

bool isJsonEntry(const String &name) { return endsWithCI(name, ".json"); }

// Read exactly len bytes at file offset into a String (small
// entries only; caller caps len).
bool readEntryText(File &f, uint32_t offset, uint32_t len, String &out) {
  if (!f.seek(offset)) return false;
  out = "";
  out.reserve(len);
  uint8_t buf[1024];
  uint32_t got = 0;
  while (got < len) {
    int want = (int)min<uint32_t>(sizeof(buf), len - got);
    int n = f.read(buf, want);
    if (n <= 0) return false;
    out.concat(buf, (unsigned int)n);
    got += (uint32_t)n;
  }
  return true;
}

struct ParsedBackup {
  std::vector<CentralEntry> entries;
  std::vector<uint32_t> dataOffsets;  // parallel: entry data start
};

// Parse + fully validate: structure, whitelist, CRC of every
// entry, manifest format/version, JSON entries parse. When
// smallTexts is non-null, JSON entry contents are kept there
// (name -> text) for the apply step.
bool parseAndValidate(const String &path, ParsedBackup &parsed,
                      BackupSummary &summary, String &err,
                      std::vector<std::pair<String, String>> *smallTexts) {
  summary = BackupSummary();
  File f = SD.open(path, FILE_READ);
  if (!f) { err = "Backup file not found on the card."; return false; }
  uint32_t fileSize = (uint32_t)f.size();
  if (fileSize < 22 || fileSize > kMaxBackupBytes) {
    f.close();
    err = "That file is not a device backup (bad size).";
    return false;
  }
  // Tail for the end-of-central-directory record.
  uint32_t tailLen = min<uint32_t>(fileSize, 65557);
  String tail;
  if (!readEntryText(f, fileSize - tailLen, tailLen, tail)) {
    f.close();
    err = "Could not read the backup file.";
    return false;
  }
  uint16_t count = 0;
  uint32_t centralSize = 0, centralOffset = 0;
  if (!parseEndOfCentral((const uint8_t *)tail.c_str(), tailLen, count,
                         centralSize, centralOffset) ||
      count == 0 || count > kMaxEntries ||
      centralOffset + centralSize > fileSize) {
    f.close();
    err = "That file is not a device backup (no ZIP directory).";
    return false;
  }
  String central;
  if (!readEntryText(f, centralOffset, centralSize, central)) {
    f.close();
    err = "Could not read the backup directory.";
    return false;
  }
  size_t pos = 0;
  for (int i = 0; i < count; i++) {
    CentralEntry e;
    size_t consumed = 0;
    if (!parseCentralEntry((const uint8_t *)central.c_str() + pos,
                           centralSize - pos, consumed, e)) {
      f.close();
      err = "Backup directory is corrupt.";
      return false;
    }
    pos += consumed;
    String name = e.name.c_str();
    if (e.method != 0 || !isSafeEntryName(e.name) || !isKnownEntry(name)) {
      f.close();
      err = "Backup contains an unexpected file: " + name;
      return false;
    }
    // Local header must agree with the central entry.
    String localText;
    if (e.localOffset >= fileSize ||
        !readEntryText(f, e.localOffset,
                       min<uint32_t>(30 + 200, fileSize - e.localOffset),
                       localText)) {
      f.close();
      err = "Backup is truncated.";
      return false;
    }
    size_t headerLen = 0;
    uint16_t method = 0;
    std::string localName;
    if (!parseLocalHeader((const uint8_t *)localText.c_str(), localText.length(),
                          headerLen, method, localName) ||
        method != 0 || localName != e.name) {
      f.close();
      err = "Backup entry header mismatch: " + name;
      return false;
    }
    uint32_t dataOffset = e.localOffset + (uint32_t)headerLen;
    if (dataOffset + e.size > centralOffset) {
      f.close();
      err = "Backup entry overruns the archive: " + name;
      return false;
    }
    // CRC the entry data (streamed).
    if (!f.seek(dataOffset)) { f.close(); err = "SD read failed."; return false; }
    uint32_t crc = 0, remaining = e.size;
    uint8_t buf[4096];
    String text;
    bool keepText = smallTexts != nullptr && isJsonEntry(name);
    if (keepText && e.size > kMaxJsonEntryBytes) {
      f.close();
      err = "Backup data file too large: " + name;
      return false;
    }
    while (remaining > 0) {
      int want = (int)min<uint32_t>(sizeof(buf), remaining);
      int n = f.read(buf, want);
      if (n <= 0) { f.close(); err = "Backup is truncated."; return false; }
      crc = crc32(buf, (size_t)n, crc);
      if (keepText) text.concat(buf, (unsigned int)n);
      remaining -= (uint32_t)n;
    }
    if (crc != e.crc) {
      f.close();
      err = "Backup file is corrupt (checksum): " + name;
      return false;
    }
    if (isJsonEntry(name)) {
      // JSON must parse (checked from kept text, or re-read small).
      String jsonText = text;
      if (!keepText) {
        if (e.size > kMaxJsonEntryBytes ||
            !readEntryText(f, dataOffset, e.size, jsonText)) {
          f.close();
          err = "Backup data file too large: " + name;
          return false;
        }
      }
      JsonDocument doc;
      if (deserializeJson(doc, jsonText)) {
        f.close();
        err = "Backup data is not valid JSON: " + name;
        return false;
      }
      if (name == kManifestName) {
        if (String(doc["format"] | "") != "eink-backup" ||
            (doc["version"] | 0) != 1) {
          f.close();
          err = "Unsupported backup format/version.";
          return false;
        }
        summary.includesBooks = doc["includesBooks"] | false;
      }
      if (keepText) smallTexts->push_back({name, text});
    }
    parsed.entries.push_back(e);
    parsed.dataOffsets.push_back(dataOffset);
    summary.files++;
    summary.totalBytes += e.size;
    if (name.startsWith("books/")) summary.books++;
    if (name.startsWith("covers/")) summary.covers++;
    if (name.startsWith("data/annotations/")) summary.annotations++;
  }
  f.close();
  bool hasManifest = false;
  for (const auto &e : parsed.entries)
    if (e.name == kManifestName) hasManifest = true;
  if (!hasManifest) {
    err = "That ZIP is not a device backup (no manifest).";
    return false;
  }
  return true;
}

String smallText(const std::vector<std::pair<String, String>> &texts,
                 const String &name) {
  for (const auto &kv : texts)
    if (kv.first == name) return kv.second;
  return "";
}

// Extract one entry to an SD path (temp sibling + rename).
bool extractEntry(File &zip, uint32_t dataOffset, uint32_t size,
                  const String &destPath) {
  String tmpPath = destPath + ".restore-tmp";
  SD.remove(tmpPath);
  File out = SD.open(tmpPath, FILE_WRITE);
  if (!out) return false;
  if (!zip.seek(dataOffset)) { out.close(); SD.remove(tmpPath); return false; }
  uint8_t buf[4096];
  uint32_t remaining = size;
  while (remaining > 0) {
    int want = (int)min<uint32_t>(sizeof(buf), remaining);
    int n = zip.read(buf, want);
    if (n <= 0 || out.write(buf, (size_t)n) != (size_t)n) {
      out.close();
      SD.remove(tmpPath);
      return false;
    }
    remaining -= (uint32_t)n;
  }
  out.close();
  SD.remove(destPath);
  if (!SD.rename(tmpPath, destPath)) {
    SD.remove(tmpPath);
    return false;
  }
  return true;
}

uint32_t fnvHashStr(const String &s) {
  uint32_t h = 2166136261u;
  for (int i = 0; i < (int)s.length(); i++) {
    h ^= (uint8_t)s[i];
    h *= 16777619u;
  }
  return h;
}

}  // namespace

bool backupValidateFile(const String &path, BackupSummary &summary,
                        String &err) {
  ParsedBackup parsed;
  return parseAndValidate(path, parsed, summary, err, nullptr);
}

bool backupApplyFile(const String &path, BackupSummary &summary,
                     String &err) {
  ParsedBackup parsed;
  std::vector<std::pair<String, String>> texts;
  if (!parseAndValidate(path, parsed, summary, err, &texts))
    return false;  // nothing applied

  File zip = SD.open(path, FILE_READ);
  if (!zip) { err = "Backup file not found on the card."; return false; }
  SD.mkdir(BOOKS_DIR);
  SD.mkdir("/books/.annotations");
  SD.mkdir("/books/.covers");
  SD.mkdir(kRestoreTmpDir);

  // Stage SD-bound files first; rename into place only after
  // every staged extract succeeds, so a failure mid-restore
  // leaves the current library/books untouched.
  struct Staged { String tmpPath; String destPath; };
  std::vector<Staged> staged;
  auto stage = [&](size_t i, const String &destPath) -> bool {
    String tmpPath = String(kRestoreTmpDir) + "/" + String((int)i) + ".tmp";
    if (!extractEntry(zip, parsed.dataOffsets[i], parsed.entries[i].size,
                      tmpPath))
      return false;
    staged.push_back({tmpPath, destPath});
    return true;
  };
  for (size_t i = 0; i < parsed.entries.size(); i++) {
    String name = parsed.entries[i].name.c_str();
    String dest;
    if (name == "data/library.json") dest = "/books/.library.json";
    else if (name == "data/fsrs.json") dest = "/fsrs.json";
    else if (name == "data/captures.json") dest = "/captures.json";
    else if (name.startsWith("data/annotations/"))
      dest = "/books/.annotations/" + baseName(name);
    else if (name.startsWith("books/"))
      dest = String(BOOKS_DIR) + "/" + baseName(name);
    else if (name.startsWith("covers/"))
      dest = "/books/.covers/" + baseName(name);
    if (dest.length() == 0) continue;  // NVS-only / manifest entries
    if (!stage(i, dest)) {
      for (const auto &st : staged) SD.remove(st.tmpPath);
      zip.close();
      err = "Restore failed while staging " + name +
            " — nothing was changed.";
      return false;
    }
  }
  zip.close();
  for (const auto &st : staged) {
    SD.remove(st.destPath);
    if (!SD.rename(st.tmpPath, st.destPath)) {
      err = "Restore failed moving files into place (" + st.destPath +
            "). Some files may already be restored.";
      return false;
    }
  }

  // NVS values last (each is a single-key write).
  String settings = smallText(texts, "data/settings.json");
  if (settings.length() > 0) Store::saveJson("settings", settings);
  String library = smallText(texts, "data/library.json");
  if (library.length() > 0) Store::saveJson("readerlib", library);
  String fsrs = smallText(texts, "data/fsrs.json");
  if (fsrs.length() > 0) Store::saveJson("fsrs", fsrs);
  String captures = smallText(texts, "data/captures.json");
  if (captures.length() > 0) Store::saveJson("captures", captures);

  String progress = smallText(texts, "data/progress.json");
  if (progress.length() > 0) {
    JsonDocument doc;
    if (!deserializeJson(doc, progress)) {
      for (JsonPair kv : doc["entries"].as<JsonObject>()) {
        String key = kv.key().c_str();
        // Only our hashed progress keys, nothing arbitrary.
        if (key.startsWith("game_rp") && key.length() == 15)
          Store::saveJson(key.c_str(), kv.value().as<String>());
      }
    }
  }
  String habits = smallText(texts, "data/habits.json");
  if (habits.length() > 0) {
    JsonDocument doc;
    if (!deserializeJson(doc, habits)) {
      for (JsonPair kv : doc["days"].as<JsonObject>()) {
        String date = kv.key().c_str();
        if (date.length() == 10)
          Store::saveHabitDay(date, (uint8_t)(kv.value().as<int>() & 0x0F));
      }
    }
  }
  // Annotation NVS fallbacks, keyed like reader.cpp.
  for (const auto &kv : texts) {
    if (!kv.first.startsWith("data/annotations/")) continue;
    String stem = stemOf(baseName(kv.first));
    // Annotations are named by book stem; the NVS key hashes the
    // full book filename, which we do not know here — SD copy
    // above is authoritative, so no NVS write is attempted.
    (void)stem;
    (void)fnvHashStr;
  }
  Serial.print("[backup] restored: ");
  Serial.println(summary.describe());
  return true;
}

}  // namespace eink
