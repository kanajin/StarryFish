#pragma once
#include "backup.h"
#include "backup_crypto.h"
#include "local_store.h"
#include <CommonCrypto/CommonCryptor.h>
#include <array>
#include <cstring>
#include <string_view>

namespace starryfish::mac::fixture {
// Test-only key from Chromium 154 KeychainKeyProvider's known-answer test:
// PBKDF2-HMAC-SHA1("mock_password", "saltysalt", 1003). Never a real keychain.
inline gbrowser::SensitiveBytes FixtureCookieCrypt(bool encrypt, std::string_view input, bool alternate_key = false) {
  if (input.size() > gbrowser::kBackupPayloadLimit) throw StorageFailure();
  if (!encrypt) {
    if (input.size() < 19 || input.substr(0, 3) != "v10" || (input.size() - 3) % 16) throw StorageFailure();
    input.remove_prefix(3);
  }
  std::array<unsigned char, 16> key{0xaf,0x0f,0x76,0x2a,0xaf,0x6d,0x7d,0x11,0x58,0x1b,0x7a,0xa8,0xce,0x72,0x18,0xde};
  if (alternate_key) key[0] ^= 0x55; // Different synthetic target-machine key.
  constexpr std::array<unsigned char, 16> iv{' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' '};
  struct Buffer { gbrowser::BackupBytes bytes; ~Buffer() { if (!bytes.empty()) gbrowser::backup_crypto::Erase(bytes.data(), bytes.size()); } } output{gbrowser::BackupBytes(input.size() + 16)};
  size_t size = 0;
  if (CCCrypt(encrypt ? kCCEncrypt : kCCDecrypt, kCCAlgorithmAES, kCCOptionPKCS7Padding, key.data(), key.size(), iv.data(), input.data(),
      input.size(), output.bytes.data(), output.bytes.size(), &size) != kCCSuccess) throw StorageFailure();
  gbrowser::BackupBytes result(size + (encrypt ? 3 : 0));
  if (encrypt) { result[0] = 'v'; result[1] = '1'; result[2] = '0'; }
  if (size) std::memcpy(result.data() + (encrypt ? 3 : 0), output.bytes.data(), size);
  return gbrowser::SensitiveBytes(std::move(result));
}
inline gbrowser::SensitiveBytes MockCookieDecrypt(std::string_view input) { return FixtureCookieCrypt(false, input); }
inline gbrowser::SensitiveBytes MockCookieEncrypt(std::string_view input) { return FixtureCookieCrypt(true, input); }
inline gbrowser::SensitiveBytes AlternateCookieDecrypt(std::string_view input) { return FixtureCookieCrypt(false, input, true); }
inline gbrowser::SensitiveBytes AlternateCookieEncrypt(std::string_view input) { return FixtureCookieCrypt(true, input, true); }
}
