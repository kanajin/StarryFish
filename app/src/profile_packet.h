#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace starryfish::packet {
// SFPACK01. PBKDF2-HMAC-SHA256 over UTF-16LE code units without a BOM.
// AES-256-GCM authenticates the magic and salt. The tag precedes ciphertext.
inline constexpr char kMagic[] = "SFPACK01";
inline constexpr size_t kSalt = sizeof(kMagic) - 1, kNonce = kSalt + 16;
inline constexpr size_t kTag = kNonce + 12, kHeader = kTag + 16;
inline constexpr uint32_t kIterations = 600000;
inline constexpr size_t kMaximumBytes = 64 * 1024 * 1024;
constexpr bool PasswordLength(size_t units) { return units >= 12 && units <= 256; }
constexpr bool ValidEnvelope(std::string_view bytes) {
  return bytes.size() > kHeader && bytes.size() <= kHeader + kMaximumBytes &&
      bytes.substr(0, kSalt) == kMagic;
}
}  // namespace starryfish::packet
