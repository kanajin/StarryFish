#include "profile_stage.h"
#include "staged_profile_path.h"
#include "backup_crypto.h"
#include "local_store.h"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

namespace gbrowser {
namespace fs = std::filesystem;
namespace {
using starryfish::mac::PrivateDirectory;
void Require(bool value) { if (!value) throw starryfish::mac::StorageFailure(); }
struct File {
  int fd;
  explicit File(int value) : fd(value) {}
  ~File() { if (fd >= 0) close(fd); }
  File(const File&) = delete;
  File& operator=(const File&) = delete;
};
struct stat Regular(int fd) {
  struct stat st{};
  Require(fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 &&
      st.st_uid == getuid() && (st.st_mode & 07777) == 0600 && st.st_size >= 0 &&
      static_cast<uint64_t>(st.st_size) <= kBackupPayloadLimit);
  return st;
}
void Same(const struct stat& a, const struct stat& b) {
  Require(a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size &&
      a.st_mtimespec.tv_sec == b.st_mtimespec.tv_sec && a.st_mtimespec.tv_nsec == b.st_mtimespec.tv_nsec &&
      a.st_ctimespec.tv_sec == b.st_ctimespec.tv_sec && a.st_ctimespec.tv_nsec == b.st_ctimespec.tv_nsec);
}
std::string Relative(const std::string& value) {
  auto path = StagedProfileRelative(value);
  // Browser runtime storage needs a dedicated logical restore adapter.
  for (const std::string reserved : {"owner", "browser"})
    Require(path != reserved && path.rfind(reserved + "/", 0) != 0);
  return path;
}
std::shared_ptr<PrivateDirectory> Parent(const fs::path& root, const std::string& relative, bool create) {
  auto directory = std::make_shared<PrivateDirectory>(root);
  for (const auto& part : fs::path(relative).parent_path()) {
    const auto name = part.native(); directory->Verify();
    struct stat st{};
    if (fstatat(directory->fd(), name.c_str(), &st, AT_SYMLINK_NOFOLLOW)) {
      Require(errno == ENOENT && create); directory->CreateChild(name);
    } else Require(S_ISDIR(st.st_mode));
    directory = std::make_shared<PrivateDirectory>(directory->path() / name);
  }
  return directory;
}
SensitiveBytes ReadBytes(const PrivateDirectory& parent, const std::string& name, size_t limit) {
  parent.Verify();
  File file(openat(parent.fd(), name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
  const auto before = Regular(file.fd);
  Require(static_cast<uint64_t>(before.st_size) <= limit);
  struct Buffer {
    BackupBytes bytes;
    ~Buffer() { if (!bytes.empty()) backup_crypto::Erase(bytes.data(), bytes.size()); }
  } buffer{BackupBytes(static_cast<size_t>(before.st_size))};
  size_t at = 0;
  while (at < buffer.bytes.size()) {
    const auto count = read(file.fd, buffer.bytes.data() + at, buffer.bytes.size() - at);
    if (count < 0 && errno == EINTR) continue;
    Require(count > 0); at += count;
  }
  Same(before, Regular(file.fd));
  struct stat current{};
  Require(!fstatat(parent.fd(), name.c_str(), &current, AT_SYMLINK_NOFOLLOW) && S_ISREG(current.st_mode));
  Same(before, current); parent.Verify();
  return SensitiveBytes(std::move(buffer.bytes));
}
}
struct NewProfileStage::Platform {
  std::shared_ptr<PrivateDirectory> directory;
  const std::string owner;
  explicit Platform(const fs::path& path) : directory(std::make_shared<PrivateDirectory>(path)),
      owner("StarryFish macOS profile v1\n" + path.filename().native() + "\n") {
    Require(directory->Read("owner") == owner);
    Require(PrivateDirectory(path / "Browser").Empty());
    const auto names = directory->Entries(2);
    Require(std::set<std::string>(names.begin(), names.end()) == std::set<std::string>{"owner", "Browser"});
  }
};
NewProfileStage::NewProfileStage(fs::path root) : root_(std::move(root)) {
  platform_ = std::make_shared<Platform>(root_);
}
void NewProfileStage::Write(const std::string& relative, const SensitiveBytes& data) {
  try {
    Require(!failed_ && !sealed_); platform_->directory->Verify();
    const auto name = Relative(relative);
    Require(entries_.size() < 512 && data.bytes().size() <= kBackupPayloadLimit - total_ &&
        std::none_of(entries_.begin(), entries_.end(), [&](const Entry& entry) { return entry.path == name; }));
    Entry entry{name, SensitiveBytes(BackupBytes(data.bytes()))};
    entries_.reserve(entries_.size() + 1);
    auto parent = Parent(root_, name, true); const auto leaf = fs::path(name).filename().native();
    File file(openat(parent->fd(), leaf.c_str(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    Require(file.fd >= 0); Regular(file.fd);
    size_t at = 0;
    while (at < data.bytes().size()) {
      const auto count = write(file.fd, data.bytes().data() + at, data.bytes().size() - at);
      if (count < 0 && errno == EINTR) continue;
      Require(count > 0); at += count;
    }
    Require(!fsync(file.fd) && !fsync(parent->fd()));
    const auto written = Regular(file.fd);
    Require(written.st_size == static_cast<off_t>(data.bytes().size()));
    Require(ReadBytes(*parent, leaf, entry.expected.bytes().size()).bytes() == entry.expected.bytes());
    struct stat named{};
    Require(!fstatat(parent->fd(), leaf.c_str(), &named, AT_SYMLINK_NOFOLLOW)); Same(written, named);
    platform_->directory->Verify();
    entries_.push_back(std::move(entry)); total_ += data.bytes().size();
  } catch (...) { failed_ = true; throw; }
}
SensitiveBytes NewProfileStage::Read(const std::string& relative) const {
  try {
    Require(!failed_); platform_->directory->Verify();
    const auto name = Relative(relative);
    const auto found = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& entry) { return entry.path == name; });
    Require(found != entries_.end());
    auto parent = Parent(root_, name, false);
    auto actual = ReadBytes(*parent, fs::path(name).filename().native(), found->expected.bytes().size());
    Require(actual.bytes() == found->expected.bytes()); platform_->directory->Verify();
    return actual;
  } catch (...) { failed_ = true; throw; }
}
void NewProfileStage::Seal() {
  Require(!failed_ && !sealed_); sealed_ = true; CheckIntegrity();
}
void NewProfileStage::CheckIntegrity() const {
  try {
    Require(!failed_ && sealed_); platform_->directory->Verify();
    const auto owner = ReadBytes(*platform_->directory, "owner", platform_->owner.size());
    Require(std::string(owner.bytes().begin(), owner.bytes().end()) == platform_->owner);
    std::set<std::string> files{"owner"}, directories{"Browser"};
    for (const auto& entry : entries_) {
      files.insert(entry.path); (void)Read(entry.path);
      for (auto slash = entry.path.find('/'); slash != std::string::npos; slash = entry.path.find('/', slash + 1))
        directories.insert(entry.path.substr(0, slash));
    }
    const auto limit = files.size() + directories.size();
    std::function<void(const PrivateDirectory&, const std::string&)> walk;
    walk = [&](const PrivateDirectory& directory, const std::string& prefix) {
      for (const auto& name : directory.Entries(limit)) {
        const auto relative = prefix + name; struct stat st{};
        Require(!fstatat(directory.fd(), name.c_str(), &st, AT_SYMLINK_NOFOLLOW));
        if (S_ISDIR(st.st_mode)) {
          Require(directories.erase(relative) == 1);
          PrivateDirectory child(directory.path() / name); walk(child, relative + "/");
        } else Require(S_ISREG(st.st_mode) && files.erase(relative) == 1);
      }
      directory.Verify();
    };
    walk(*platform_->directory, "");
    Require(files.empty() && directories.empty()); platform_->directory->Verify();
  } catch (...) { failed_ = true; throw; }
}
}

namespace starryfish::mac {
std::string ProfileStore::CreatePrepared(const std::string& name,
    const std::function<void(gbrowser::NewProfileStage&)>& prepare,
    const std::function<bool(const gbrowser::NewProfileStage&)>& verify) {
  const auto owned_prepare = prepare; const auto owned_verify = verify;
  const auto require = [](bool value) { if (!value) throw StorageFailure(); };
  require(owned_prepare && owned_verify && !preparing_);
  const auto profile = NewProfile(name); auto next = profiles_; next.push_back(profile);
  const auto selected = selected_; require(!selected.empty());
  preparing_ = true;
  struct Guard { bool& active; ~Guard() { active = false; } } guard{preparing_};
  root_->Verify(); profiles_root_->Verify();
  auto pending = PrivateDirectory::CreateUnder(root_->path(), "PendingProfiles");
  pending->CreateChild(profile.id);
  auto directory = std::make_shared<PrivateDirectory>(pending->path() / profile.id);
  directory->CreateFile("owner", "StarryFish macOS profile v1\n" + profile.id + "\n");
  directory->CreateChild("Browser");
  gbrowser::NewProfileStage stage(directory->path());
  owned_prepare(stage); stage.Seal(); require(owned_verify(stage)); stage.CheckIntegrity();
  directory->Verify(); pending->Verify(); profiles_root_->Verify(); root_->Verify();
  require(root_->Read("profiles.state") == state_->bytes());
  struct stat before{}; require(!fstat(directory->fd(), &before));
  // No callback runs after this point. A failed commit never selects the new ID.
  bool moved = false;
  try {
    require(!renameatx_np(pending->fd(), profile.id.c_str(), profiles_root_->fd(), profile.id.c_str(), RENAME_EXCL));
    moved = true;
    require(!fsync(pending->fd()) && !fsync(profiles_root_->fd()));
    auto published = std::make_shared<PrivateDirectory>(profiles_root_->path() / profile.id);
    struct stat after{}; require(!fstat(published->fd(), &after) && before.st_dev == after.st_dev && before.st_ino == after.st_ino);
    stage.root_ = published->path(); stage.platform_->directory = published; stage.CheckIntegrity();
    preparing_ = false;
    Save(std::move(next), selected);
    return profile.id;
  } catch (...) {
    if (moved) throw StorageFailure(WriteOutcome::Unknown);
    throw;
  }
}
}
