#include "backup.h"
#include "backup_crypto.h"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace gbrowser {
namespace {
using namespace backup_crypto;
constexpr size_t kPrefix = kHeader + kTag;
constexpr std::array<uint8_t, 8> kMagic{'G', 'B', 'R', 'B', 'A', 'K', '0', '1'};
void Require(bool valid, const char* message) {
  if (!valid) throw std::runtime_error(message);
}
struct WipeBuffer {
  BackupBytes bytes;
  explicit WipeBuffer(size_t size) : bytes(size) {}
  ~WipeBuffer() { if (!bytes.empty()) Erase(bytes.data(), bytes.size()); }
};
void Put32(BackupBytes& bytes, size_t offset, uint32_t value) {
  for (size_t i = 0; i < 4; ++i) bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
}
uint32_t Get32(const BackupBytes& bytes, size_t offset) {
  uint32_t value = 0;
  for (size_t i = 0; i < 4; ++i) value |= static_cast<uint32_t>(bytes[offset + i]) << (8 * i);
  return value;
}

}  // namespace

void ValidateBackupPassword(const SensitiveBytes& password) {
  Require(!password.bytes().empty() && password.bytes().size() <= 1024,
          "Backup password must contain 1 to 1024 bytes");
}
SensitiveBytes::SensitiveBytes(BackupBytes&& bytes) noexcept { bytes_.swap(bytes); }
SensitiveBytes::~SensitiveBytes() {
  if (!bytes_.empty()) Erase(bytes_.data(), bytes_.size());
}
SensitiveBytes::SensitiveBytes(SensitiveBytes&& other) noexcept { bytes_.swap(other.bytes_); }
SensitiveBytes& SensitiveBytes::operator=(SensitiveBytes&& other) noexcept {
  if (this != &other) {
    if (!bytes_.empty()) Erase(bytes_.data(), bytes_.size());
    bytes_.clear(); bytes_.swap(other.bytes_);
  }
  return *this;
}
BackupBytes SealBackup(const SensitiveBytes& payload, const SensitiveBytes& password) {
  ValidateBackupPassword(password);
  Require(!payload.bytes().empty() && payload.bytes().size() <= kBackupPayloadLimit,
          "Backup payload must contain 1 byte to 16 MiB");
  BackupBytes packet(kPrefix + payload.bytes().size());
  std::copy(kMagic.begin(), kMagic.end(), packet.begin());
  Put32(packet, 8, 1); Put32(packet, 12, 1); Put32(packet, 16, kIterations);
  Put32(packet, 20, static_cast<uint32_t>(payload.bytes().size()));
  Random(packet.data() + 24, 28);
  Crypt(true, packet, payload.bytes().data(), static_cast<uint32_t>(payload.bytes().size()),
        packet.data() + kPrefix, packet.data() + kHeader, password);
  return packet;
}
SensitiveBytes OpenBackup(const BackupBytes& packet, const SensitiveBytes& password) {
  ValidateBackupPassword(password);
  Require(packet.size() >= kPrefix && std::equal(kMagic.begin(), kMagic.end(), packet.begin()),
          "Invalid backup envelope");
  Require(Get32(packet, 8) == 1 && Get32(packet, 12) == 1 && Get32(packet, 16) == kIterations,
          "Unsupported backup version or cryptographic parameters");
  const auto length = Get32(packet, 20);
  Require(length > 0 && length <= kBackupPayloadLimit && packet.size() == kPrefix + length,
          "Invalid backup envelope length");
  WipeBuffer plaintext(length);
  // Platform APIs accept a mutable tag pointer; preserve the borrowed packet.
  std::array<uint8_t, kTag> tag{};
  std::copy_n(packet.data() + kHeader, kTag, tag.data());
  Crypt(false, packet, packet.data() + kPrefix, length, plaintext.bytes.data(), tag.data(), password);
  return SensitiveBytes(std::move(plaintext.bytes));
}
}  // namespace gbrowser
