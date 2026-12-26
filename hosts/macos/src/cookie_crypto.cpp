#include "cookie_crypto.h"
#include "backup_crypto.h"
#include "local_store.h"
#include <CommonCrypto/CommonCryptor.h>
#include <CommonCrypto/CommonKeyDerivation.h>
#include <array>
#include <cstring>
#include <utility>
#include <unistd.h>

namespace starryfish::mac {
namespace {
void Need(bool value) { if (!value) throw StorageFailure(); }
struct Buffer {
  gbrowser::BackupBytes bytes;
  ~Buffer() { if (!bytes.empty()) gbrowser::backup_crypto::Erase(bytes.data(),bytes.size()); }
};
gbrowser::SensitiveBytes Derive(const gbrowser::SensitiveBytes& password) {
  Need(!password.bytes().empty() && password.bytes().size() <= 1024);
  constexpr std::array<uint8_t,9> salt{'s','a','l','t','y','s','a','l','t'};
  Buffer key{gbrowser::BackupBytes(16)};
  Need(CCKeyDerivationPBKDF(kCCPBKDF2,reinterpret_cast<const char*>(password.bytes().data()),password.bytes().size(),
      salt.data(),salt.size(),kCCPRFHmacAlgSHA1,1003,key.bytes.data(),key.bytes.size()) == kCCSuccess);
  return gbrowser::SensitiveBytes(std::move(key.bytes));
}
gbrowser::SensitiveBytes Crypt(bool encrypt, std::string_view input, const gbrowser::SensitiveBytes& key) {
  Need(input.size() <= gbrowser::kBackupPayloadLimit);
  if (encrypt) Need(input.size() >= 32);
  else {
    Need(input.size() >= 51 && input.substr(0,3) == "v10" && (input.size()-3)%16 == 0);
    input.remove_prefix(3);
  }
  constexpr std::array<uint8_t,16> iv{' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' '};
  Buffer output{gbrowser::BackupBytes(input.size()+16)}; size_t length = 0;
  Need(CCCrypt(encrypt ? kCCEncrypt : kCCDecrypt,kCCAlgorithmAES,encrypt ? kCCOptionPKCS7Padding : 0,
      key.bytes().data(),key.bytes().size(),iv.data(),input.data(),input.size(),output.bytes.data(),output.bytes.size(),&length) == kCCSuccess);
  if (!encrypt) {
    Need(length == input.size()); const auto padding = output.bytes[length-1];
    unsigned invalid = padding == 0 || padding > 16;
    // This runtime can return success with invalid PKCS#7 padding still present.
    for (size_t i = 0; i < 16; ++i) invalid |= (i < padding) * (output.bytes[length-1-i] ^ padding);
    Need(!invalid); length -= padding;
  }
  Need(length >= (encrypt ? 48u : 32u) && length <= gbrowser::kBackupPayloadLimit - (encrypt ? 3u : 0u));
  gbrowser::BackupBytes result(length+(encrypt ? 3u : 0u));
  if (encrypt) { result[0]='v'; result[1]='1'; result[2]='0'; }
  std::memcpy(result.data()+(encrypt ? 3 : 0),output.bytes.data(),length);
  return gbrowser::SensitiveBytes(std::move(result));
}
}
CookieCryptor::CookieCryptor(gbrowser::SensitiveBytes password) : key_(Derive(password)), owner_pid_(getpid()) {}
gbrowser::SensitiveBytes CookieCryptor::Encrypt(std::string_view plaintext) const {
  Need(owner_pid_ == getpid()); return Crypt(true,plaintext,key_);
}
gbrowser::SensitiveBytes CookieCryptor::Decrypt(std::string_view ciphertext) const {
  Need(owner_pid_ == getpid()); return Crypt(false,ciphertext,key_);
}
}
