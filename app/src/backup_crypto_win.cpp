#include "backup_crypto.h"
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <stdexcept>

namespace gbrowser::backup_crypto {
namespace {
void Require(bool valid, const char* message) { if (!valid) throw std::runtime_error(message); }
void Checked(NTSTATUS status) { Require(status >= 0, "Backup cryptographic operation failed"); }
struct Algorithm {
  BCRYPT_ALG_HANDLE handle = nullptr;
  ~Algorithm() { if (handle) BCryptCloseAlgorithmProvider(handle, 0); }
  Algorithm() = default;
  Algorithm(const Algorithm&) = delete;
  Algorithm& operator=(const Algorithm&) = delete;
};
struct Key {
  BCRYPT_KEY_HANDLE handle = nullptr;
  ~Key() { if (handle) BCryptDestroyKey(handle); }
  Key() = default;
  Key(const Key&) = delete;
  Key& operator=(const Key&) = delete;
};
struct DerivedKey {
  std::array<uint8_t, 32> bytes{};
  ~DerivedKey() { SecureZeroMemory(bytes.data(), bytes.size()); }
};
struct WipeBuffer {
  BackupBytes bytes;
  explicit WipeBuffer(size_t size) : bytes(size) {}
  ~WipeBuffer() { if (!bytes.empty()) Erase(bytes.data(), bytes.size()); }
};
}  // namespace
void Erase(void* bytes, size_t size) noexcept { if (size) SecureZeroMemory(bytes, size); }
void Random(uint8_t* bytes, uint32_t size) {
  Checked(BCryptGenRandom(nullptr, bytes, size, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}
void Crypt(bool encrypt, const BackupBytes& header, const uint8_t* input, uint32_t length,
           uint8_t* output, uint8_t* tag, const SensitiveBytes& password) {
  Algorithm prf, aes;
  Checked(BCryptOpenAlgorithmProvider(&prf.handle, BCRYPT_SHA256_ALGORITHM, nullptr,
                                      BCRYPT_ALG_HANDLE_HMAC_FLAG));
  DerivedKey derived;
  Checked(BCryptDeriveKeyPBKDF2(prf.handle,
      const_cast<PUCHAR>(password.bytes().data()), static_cast<ULONG>(password.bytes().size()),
      const_cast<PUCHAR>(header.data() + 24), 16, kIterations, derived.bytes.data(),
      static_cast<ULONG>(derived.bytes.size()), 0));
  Checked(BCryptOpenAlgorithmProvider(&aes.handle, BCRYPT_AES_ALGORITHM, nullptr, 0));
  Checked(BCryptSetProperty(aes.handle, BCRYPT_CHAINING_MODE,
      reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
      static_cast<ULONG>(sizeof(BCRYPT_CHAIN_MODE_GCM)), 0));
  DWORD object_size = 0, returned = 0;
  Checked(BCryptGetProperty(aes.handle, BCRYPT_OBJECT_LENGTH,
      reinterpret_cast<PUCHAR>(&object_size), sizeof(object_size), &returned, 0));
  Require(returned == sizeof(object_size) && object_size > 0 && object_size <= 1024 * 1024,
          "Invalid backup key object size");
  WipeBuffer object(object_size);
  Key key; // Destroy CNG key before wiping/freeing its object buffer.
  Checked(BCryptGenerateSymmetricKey(aes.handle, &key.handle, object.bytes.data(), object_size,
      derived.bytes.data(), static_cast<ULONG>(derived.bytes.size()), 0));
  BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
  BCRYPT_INIT_AUTH_MODE_INFO(info);
  info.pbNonce = const_cast<PUCHAR>(header.data() + 40); info.cbNonce = 12;
  info.pbAuthData = const_cast<PUCHAR>(header.data()); info.cbAuthData = static_cast<ULONG>(kHeader);
  info.pbTag = tag; info.cbTag = static_cast<ULONG>(kTag);
  ULONG written = 0;
  const auto status = encrypt
      ? BCryptEncrypt(key.handle, const_cast<PUCHAR>(input), length, &info, nullptr, 0,
                      output, length, &written, 0)
      : BCryptDecrypt(key.handle, const_cast<PUCHAR>(input), length, &info, nullptr, 0,
                      output, length, &written, 0);
  // On authentication failure the caller's private plaintext buffer is wiped;
  // no bytes are returned. Do not log input, passwords, keys, or plaintext.
  Require(status >= 0 && written == length, "Backup password is incorrect or data could not be authenticated");
}
}  // namespace gbrowser::backup_crypto
