#include "backup.h"
#include "backup_crypto.h"
#include "profile_archive.h"
#include "profile_packet.h"
#include "local_store.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

namespace gbrowser {
namespace fs = std::filesystem;
namespace {
using starryfish::mac::PrivateDirectory;
void Require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
struct File {
  int fd;
  ~File() { if (fd >= 0) close(fd); }
  File(const File&) = delete;
  File& operator=(const File&) = delete;
  explicit File(int value) : fd(value) {}
};
std::shared_ptr<PrivateDirectory> Parent(const fs::path& path) {
  const auto& text = path.native();
  Require(path.is_absolute() && path == path.lexically_normal() && !path.filename().empty() &&
      text.size() <= 8192 && std::none_of(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == 127; }),
      "Backup requires an absolute local file path without links or traversal");
  auto parent = PrivateDirectory::OpenOwned(path.parent_path());
  struct statfs volume{};
  Require(!fstatfs(parent->fd(), &volume) && (volume.f_flags & MNT_LOCAL), "Backup requires a local volume");
  return parent;
}
void Missing(const PrivateDirectory& parent, const std::string& name) {
  parent.Verify(); struct stat st{};
  Require(fstatat(parent.fd(), name.c_str(), &st, AT_SYMLINK_NOFOLLOW) == -1 && errno == ENOENT,
      "Backup destination already exists or cannot be checked; choose a new filename");
}
struct stat Regular(int fd) {
  struct stat st{}; struct statfs volume{};
  Require(fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 &&
      !fstatfs(fd, &volume) && (volume.f_flags & MNT_LOCAL), "Backup is not a single regular local file");
  return st;
}
void Same(const struct stat& before, const struct stat& after) {
  Require(before.st_dev == after.st_dev && before.st_ino == after.st_ino && before.st_size == after.st_size &&
      before.st_mtimespec.tv_sec == after.st_mtimespec.tv_sec && before.st_mtimespec.tv_nsec == after.st_mtimespec.tv_nsec &&
      before.st_ctimespec.tv_sec == after.st_ctimespec.tv_sec && before.st_ctimespec.tv_nsec == after.st_ctimespec.tv_nsec,
      "Backup changed during the operation; source and staging evidence retained");
}
void Named(const PrivateDirectory& parent, const std::string& name, const struct stat& held) {
  parent.Verify(); struct stat current{};
  Require(!fstatat(parent.fd(), name.c_str(), &current, AT_SYMLINK_NOFOLLOW) &&
      S_ISREG(current.st_mode) && current.st_nlink == 1, "Backup file identity changed");
  Same(held, current);
}
void SavePacket(const fs::path& target, const BackupBytes& packet, size_t header=68, size_t limit=kBackupPayloadLimit) {
  Require(packet.size() > header && packet.size() <= limit + header, "Encrypted backup length is invalid");
  auto parent = Parent(target); const auto leaf = target.filename().native(); Missing(*parent, leaf);
  std::array<uint8_t, 16> random{}; backup_crypto::Random(random.data(), random.size());
  std::string stage = "gbrowser-file-";
  constexpr char hex[] = "0123456789abcdef";
  for (auto byte : random) { stage += hex[byte >> 4]; stage += hex[byte & 15]; } stage += ".pending";
  File file(openat(parent->fd(), stage.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
  Require(file.fd >= 0, "Cannot create encrypted backup staging file");
  // Every failure after creation preserves the encrypted staging evidence.
  Require(!fchmod(file.fd, 0600) && !flock(file.fd, LOCK_EX | LOCK_NB), "Cannot protect encrypted backup staging file");
  Regular(file.fd);
  size_t offset = 0;
  while (offset < packet.size()) {
    const auto count = write(file.fd, packet.data() + offset, packet.size() - offset);
    if (count < 0 && errno == EINTR) continue;
    Require(count > 0, "Cannot write encrypted backup; staging evidence retained"); offset += count;
  }
  Require(!fsync(file.fd), "Cannot sync encrypted backup; staging evidence retained");
  const auto before = Regular(file.fd);
  Require(before.st_size == static_cast<off_t>(packet.size()) && before.st_uid == getuid() && !(before.st_mode & 077),
      "Encrypted backup staging identity or permissions changed");
  Named(*parent, stage, before); Missing(*parent, leaf);
  Require(!renameatx_np(parent->fd(), stage.c_str(), parent->fd(), leaf.c_str(), RENAME_EXCL),
      "Cannot publish encrypted backup; no overwrite and staging evidence retained");
  // Renaming updates ctime. Check the open file and published name afterwards.
  const auto published = Regular(file.fd);
  Require(published.st_dev == before.st_dev && published.st_ino == before.st_ino && published.st_size == before.st_size,
      "Backup publication is uncertain; inspect the destination before retrying");
  Named(*parent, leaf, published);
  Require(!fsync(parent->fd()), "Backup publication is uncertain; inspect the destination before retrying");
  parent->Verify();
}
}
fs::path ValidateBackupDestination(const fs::path& destination) {
  auto parent = Parent(destination); Missing(*parent, destination.filename().native()); return destination;
}
void SaveBackupFile(const fs::path& destination, const SensitiveBytes& payload, const SensitiveBytes& password) {
  const auto target = ValidateBackupDestination(destination);
  const auto packet = SealBackup(payload, password); SavePacket(target, packet);
}
PreparedBackupWrite::PreparedBackupWrite(SensitiveBytes envelope, fs::path destination)
    : envelope_(std::move(envelope)), destination_(std::move(destination)) {}
void PreparedBackupWrite::Save() {
  Require(!consumed_, "Backup save already consumed; a second save is rejected"); consumed_ = true;
  struct EraseEnvelope {
    SensitiveBytes& envelope;
    ~EraseEnvelope() { envelope = SensitiveBytes(BackupBytes{}); }
  } erase{envelope_};
  const auto target = ValidateBackupDestination(destination_); SavePacket(target, envelope_.bytes());
}
static SensitiveBytes ReadPacket(const fs::path& source, const SensitiveBytes& password, size_t header, size_t limit,
                                 SensitiveBytes (*open_packet)(const BackupBytes&, const SensitiveBytes&)) {
  auto parent = Parent(source); const auto leaf = source.filename().native();
  File file(openat(parent->fd(), leaf.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
  const auto before = Regular(file.fd);
  Require(!flock(file.fd, LOCK_SH | LOCK_NB), "Backup is in use");
  Require(before.st_size > static_cast<off_t>(header) && before.st_size <= static_cast<off_t>(limit + header), "Backup file length is invalid");
  Named(*parent, leaf, before);
  BackupBytes packet(static_cast<size_t>(before.st_size)); size_t offset = 0;
  while (offset < packet.size()) {
    const auto count = read(file.fd, packet.data() + offset, packet.size() - offset);
    if (count < 0 && errno == EINTR) continue;
    Require(count > 0, "Cannot read complete backup"); offset += count;
  }
  Same(before, Regular(file.fd)); Named(*parent, leaf, before);
  auto result = open_packet(packet, password);
  Same(before, Regular(file.fd)); Named(*parent, leaf, before); return result;
}
SensitiveBytes LoadBackupFile(const fs::path& source, const SensitiveBytes& password) {
  ValidateBackupPassword(password);
  return ReadPacket(source, password, 68, kBackupPayloadLimit, OpenBackup);
}
void WriteProfileArchive(const fs::path& target, const SensitiveBytes& data, const SensitiveBytes& password) {
  using namespace starryfish::packet;
  SavePacket(ValidateBackupDestination(target), SealProfile(data, password), kHeader, kMaximumBytes);
}
SensitiveBytes ReadProfileArchive(const fs::path& source, const SensitiveBytes& password) {
  using namespace starryfish::packet;
  return ReadPacket(source, password, kHeader, kMaximumBytes, OpenProfilePacket);
}
}
