#pragma once
//
// backup_logic.h — pure ZIP (stored entries only) encode/decode
// helpers for device backup/restore (src/backup.cpp).
//
// No Arduino/SD dependency, so this is host-testable: the device
// streams entries through these header builders, and validates a
// restore file with these parsers + CRC32 before applying it.
// ZIP64 is not supported: backups are capped well under 4 GB and
// 65535 entries by the caller, and oversize archives are rejected.
//

#include <stddef.h>
#include <stdint.h>
#include <string>

namespace eink {
namespace backupfeat {

// Standard ZIP CRC32 (IEEE, reflected). Pass crc=0 to start;
// chain calls to checksum a stream in chunks.
inline uint32_t crc32(const uint8_t *data, size_t len, uint32_t crc = 0) {
  crc = ~crc;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int k = 0; k < 8; k++)
      crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1));
  }
  return ~crc;
}

inline void putU16(std::string &out, uint16_t v) {
  out += (char)(v & 0xFF);
  out += (char)((v >> 8) & 0xFF);
}
inline void putU32(std::string &out, uint32_t v) {
  out += (char)(v & 0xFF);
  out += (char)((v >> 8) & 0xFF);
  out += (char)((v >> 16) & 0xFF);
  out += (char)((v >> 24) & 0xFF);
}
inline uint16_t getU16(const uint8_t *p) {
  return (uint16_t)(p[0] | (p[1] << 8));
}
inline uint32_t getU32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// Fixed DOS date/time (2026-01-01 00:00) — backups do not need
// per-file timestamps, and the device clock may not be set.
static const uint16_t kDosTime = 0;
static const uint16_t kDosDate = (uint16_t)(((2026 - 1980) << 9) | (1 << 5) | 1);

// Local file header for one stored (method 0) entry.
inline std::string localHeader(const std::string &name, uint32_t size,
                               uint32_t crc) {
  std::string out;
  putU32(out, 0x04034b50u);  // PK\x03\x04
  putU16(out, 20);           // version needed
  putU16(out, 0x0800);       // flags: UTF-8 names
  putU16(out, 0);            // method: stored
  putU16(out, kDosTime);
  putU16(out, kDosDate);
  putU32(out, crc);
  putU32(out, size);         // compressed == uncompressed
  putU32(out, size);
  putU16(out, (uint16_t)name.size());
  putU16(out, 0);            // extra field length
  out += name;
  return out;
}

// Central directory header for one stored entry.
inline std::string centralHeader(const std::string &name, uint32_t size,
                                 uint32_t crc, uint32_t localOffset) {
  std::string out;
  putU32(out, 0x02014b50u);  // PK\x01\x02
  putU16(out, 20);           // version made by
  putU16(out, 20);           // version needed
  putU16(out, 0x0800);
  putU16(out, 0);
  putU16(out, kDosTime);
  putU16(out, kDosDate);
  putU32(out, crc);
  putU32(out, size);
  putU32(out, size);
  putU16(out, (uint16_t)name.size());
  putU16(out, 0);  // extra
  putU16(out, 0);  // comment
  putU16(out, 0);  // disk number
  putU16(out, 0);  // internal attrs
  putU32(out, 0);  // external attrs
  putU32(out, localOffset);
  out += name;
  return out;
}

// End of central directory record.
inline std::string endOfCentral(uint16_t count, uint32_t centralSize,
                                uint32_t centralOffset) {
  std::string out;
  putU32(out, 0x06054b50u);  // PK\x05\x06
  putU16(out, 0);            // disk
  putU16(out, 0);            // central disk
  putU16(out, count);
  putU16(out, count);
  putU32(out, centralSize);
  putU32(out, centralOffset);
  putU16(out, 0);  // comment length
  return out;
}

struct CentralEntry {
  std::string name;
  uint16_t method = 0;
  uint32_t crc = 0;
  uint32_t size = 0;         // uncompressed (== compressed, stored)
  uint32_t localOffset = 0;
};

// Parse the end-of-central-directory record from a tail buffer
// (the last up-to-64KB of the file). False if not a ZIP.
inline bool parseEndOfCentral(const uint8_t *buf, size_t len,
                              uint16_t &count, uint32_t &centralSize,
                              uint32_t &centralOffset) {
  if (!buf || len < 22) return false;
  // Scan backwards for the EOCD signature (comment may follow
  // the fixed part in foreign zips; ours has none).
  for (size_t i = len - 22 + 1; i-- > 0;) {
    if (getU32(buf + i) != 0x06054b50u) continue;
    uint16_t commentLen = getU16(buf + i + 20);
    if (i + 22 + commentLen != len) continue;
    count = getU16(buf + i + 10);
    centralSize = getU32(buf + i + 12);
    centralOffset = getU32(buf + i + 16);
    return count != 0xFFFF && centralSize != 0xFFFFFFFFu &&
           centralOffset != 0xFFFFFFFFu;  // no ZIP64
  }
  return false;
}

// Parse one central directory entry at buf; consumed = bytes used.
inline bool parseCentralEntry(const uint8_t *buf, size_t len,
                              size_t &consumed, CentralEntry &out) {
  consumed = 0;
  if (!buf || len < 46 || getU32(buf) != 0x02014b50u) return false;
  out.method = getU16(buf + 10);
  out.crc = getU32(buf + 16);
  uint32_t compSize = getU32(buf + 20);
  out.size = getU32(buf + 24);
  uint16_t nameLen = getU16(buf + 28);
  uint16_t extraLen = getU16(buf + 30);
  uint16_t commentLen = getU16(buf + 32);
  out.localOffset = getU32(buf + 42);
  if (compSize != out.size) return false;  // stored only
  if (out.size == 0xFFFFFFFFu || out.localOffset == 0xFFFFFFFFu)
    return false;  // no ZIP64
  consumed = 46u + nameLen + extraLen + commentLen;
  if (consumed > len) return false;
  out.name.assign((const char *)buf + 46, nameLen);
  return true;
}

// Parse a local file header at buf; headerLen includes the name.
// nameOut receives the entry name (must match the central entry).
inline bool parseLocalHeader(const uint8_t *buf, size_t len,
                             size_t &headerLen, uint16_t &method,
                             std::string &nameOut) {
  headerLen = 0;
  if (!buf || len < 30 || getU32(buf) != 0x04034b50u) return false;
  method = getU16(buf + 8);
  uint16_t nameLen = getU16(buf + 26);
  uint16_t extraLen = getU16(buf + 28);
  headerLen = 30u + nameLen + extraLen;
  if (headerLen > len) return false;
  nameOut.assign((const char *)buf + 30, nameLen);
  return true;
}

// Entry names we accept in a restore file: relative, no traversal,
// no backslashes/drive letters, no control chars, sane length.
// (The caller additionally whitelists the exact known paths.)
inline bool isSafeEntryName(const std::string &name) {
  if (name.empty() || name.size() > 200) return false;
  if (name[0] == '/' || name[0] == '.') return false;
  for (size_t i = 0; i < name.size(); i++) {
    unsigned char c = (unsigned char)name[i];
    if (c < 0x20 || c == '\\' || c == ':') return false;
    if (c == '.' && i + 1 < name.size() && name[i + 1] == '.' &&
        (i == 0 || name[i - 1] == '/') &&
        (i + 2 >= name.size() || name[i + 2] == '/'))
      return false;  // ".." path component
  }
  return true;
}

}  // namespace backupfeat
}  // namespace eink
