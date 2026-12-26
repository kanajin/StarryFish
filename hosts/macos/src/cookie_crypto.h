#pragma once
#include "backup.h"
#include <string_view>

namespace starryfish::mac {
// Fixed Chromium 154 v10 format, not an authenticated backup envelope.
// Caller supplies the existing, trusted Safe Storage password as owned bytes;
// no Keychain I/O, password creation, environment lookup or test-key fallback.
// Call ReadClosedCookies to independently verify the decrypted domain digest.
class CookieCryptor {
 public:
  explicit CookieCryptor(gbrowser::SensitiveBytes password);
  CookieCryptor(const CookieCryptor&) = delete;
  CookieCryptor& operator=(const CookieCryptor&) = delete;
  // Raw OSCrypt plaintext includes the 32-byte domain digest, even for an
  // empty cookie value. Buffers and retained derived key are owned and wiped.
  gbrowser::SensitiveBytes Encrypt(std::string_view plaintext) const;
  gbrowser::SensitiveBytes Decrypt(std::string_view ciphertext) const;
 private:
  gbrowser::SensitiveBytes key_;
  const int owner_pid_;
};
}
