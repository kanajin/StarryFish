#include "closed_leveldb.h"
#include "backup.h"
#include "backup_crypto.h"
#include "local_store.h"
#include "closed_source_locks.h"
#include "helpers/memenv/memenv.h"
#include "leveldb/db.h"
#include "leveldb/env.h"
#include "leveldb/write_batch.h"
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <map>
#include <memory>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

namespace starryfish::mac {
namespace {
constexpr size_t kDiskBudget = 64 * 1024 * 1024;
void Need(bool value) { if (!value) throw StorageFailure(); }
struct File {
  int fd;
  explicit File(int value) : fd(value) { Need(fd >= 0); }
  ~File() { close(fd); }
  File(const File&) = delete;
};
struct Buffer {
  gbrowser::BackupBytes bytes;
  explicit Buffer(size_t size = 0) : bytes(size) {}
  ~Buffer() { if (!bytes.empty()) gbrowser::backup_crypto::Erase(bytes.data(), bytes.size()); }
};
struct stat Regular(int fd) {
  struct stat st{};
  Need(!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_uid == getuid() &&
      !(st.st_mode & 077) && st.st_size >= 0 && static_cast<uint64_t>(st.st_size) <= kDiskBudget);
  return st;
}
void Same(const struct stat& a, const struct stat& b) {
  Need(a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_mode == b.st_mode && a.st_uid == b.st_uid &&
      a.st_nlink == b.st_nlink && a.st_size == b.st_size &&
      a.st_mtimespec.tv_sec == b.st_mtimespec.tv_sec && a.st_mtimespec.tv_nsec == b.st_mtimespec.tv_nsec &&
      a.st_ctimespec.tv_sec == b.st_ctimespec.tv_sec && a.st_ctimespec.tv_nsec == b.st_ctimespec.tv_nsec);
}
bool Digits(const std::string& text) {
  return text.size() >= 6 && text.size() <= 20 && text.find_first_not_of("0123456789") == text.npos;
}
bool DatabaseFile(const std::string& name) {
  if (name == "CURRENT" || name == "LOCK" || name == "LOG" || name == "LOG.old") return true;
  if (name.rfind("MANIFEST-", 0) == 0) return Digits(name.substr(9));
  const auto dot = name.find('.');
  return dot != name.npos && Digits(name.substr(0, dot)) &&
      (name.substr(dot) == ".ldb" || name.substr(dot) == ".sst" || name.substr(dot) == ".log" || name.substr(dot) == ".dbtmp");
}
std::vector<std::string> Names(const PrivateDirectory& directory) {
  auto names = directory.Entries(512); std::sort(names.begin(), names.end()); return names;
}
}
struct ClosedLevelDb::Platform {
  std::shared_ptr<PrivateDirectory> directory;
  std::unique_ptr<File> lock;
  struct stat lock_identity{};
  const pid_t owner = getpid();
  bool registered = false, observed = false;
  mutable bool failed = false;
  std::vector<std::string> names;
  std::map<std::string, struct stat> identities;
  explicit Platform(const std::filesystem::path& path) : directory(std::make_shared<PrivateDirectory>(path)) {
    auto& registry = closed_source::All(); std::lock_guard guard(registry.mutex);
    try {
      struct stat named{}; Need(!fstatat(directory->fd(), "LOCK", &named, AT_SYMLINK_NOFOLLOW));
      Need(S_ISREG(named.st_mode) && named.st_nlink == 1 && named.st_uid == getuid() && !(named.st_mode & 077) && named.st_size == 0);
      Need(!registry.held.count({named.st_dev, named.st_ino}));
      lock = std::make_unique<File>(openat(directory->fd(), "LOCK", O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
      lock_identity = Regular(lock->fd); Same(named, lock_identity);
      struct flock exclusion{}; exclusion.l_type = F_WRLCK; exclusion.l_whence = SEEK_SET;
      Need(!fcntl(lock->fd, F_SETLK, &exclusion)); directory->Verify();
      Need(registry.held.insert({lock_identity.st_dev, lock_identity.st_ino}).second); registered = true;
    } catch (...) { lock.reset(); throw; }
  }
  ~Platform() {
    auto& registry = closed_source::All(); std::lock_guard guard(registry.mutex);
    // Close before unregistering so another reader cannot acquire and then
    // lose its process lock when this descriptor closes.
    lock.reset(); if (registered) registry.held.erase({lock_identity.st_dev, lock_identity.st_ino});
  }
  void Verify() const {
    Need(!failed && owner == getpid()); directory->Verify(); Same(lock_identity, Regular(lock->fd));
    struct stat named{}; Need(!fstatat(directory->fd(), "LOCK", &named, AT_SYMLINK_NOFOLLOW)); Same(lock_identity, named);
    if (observed) {
      Need(Names(*directory) == names);
      for (const auto& [name, before] : identities) {
        Need(!fstatat(directory->fd(), name.c_str(), &named, AT_SYMLINK_NOFOLLOW)); Same(before, named);
      }
    }
  }
};
ClosedLevelDb::ClosedLevelDb(const std::filesystem::path& directory) : platform_(std::make_unique<Platform>(directory)) {}
ClosedLevelDb::~ClosedLevelDb() = default;
void ClosedLevelDb::Verify() const {
  try { platform_->Verify(); } catch (...) { platform_->failed = true; throw; }
}
ClosedLevelDbImage ClosedLevelDb::ReadFileImage() const {
  try {
    auto& state = *platform_; state.Verify(); ClosedLevelDbImage result;
    const auto& directory = *state.directory; const auto held_lock = state.lock_identity;
    const auto names = Names(directory); Need(!names.empty());
    std::map<std::string, struct stat> identities;
    std::string manifest;
    size_t total = 0;
    for (const auto& name : names) {
      Need(DatabaseFile(name));
      if (name == "LOCK") { identities.emplace(name, held_lock); result.files.push_back({name,gbrowser::SensitiveBytes(gbrowser::BackupBytes())}); continue; }
      auto& registry = closed_source::All(); std::lock_guard guard(registry.mutex);
      struct stat named{}; Need(!fstatat(directory.fd(), name.c_str(), &named, AT_SYMLINK_NOFOLLOW));
      Need(!registry.held.count({named.st_dev, named.st_ino}));
      File input(openat(directory.fd(), name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
      const auto before = Regular(input.fd); Same(named, before);
      Need(static_cast<uint64_t>(before.st_size) <= kDiskBudget - total); total += before.st_size;
      Buffer bytes(static_cast<size_t>(before.st_size));
      size_t at = 0;
      while (at < bytes.bytes.size()) {
        const auto count = read(input.fd, bytes.bytes.data() + at, bytes.bytes.size() - at);
        if (count < 0 && errno == EINTR) continue;
        Need(count > 0); at += count;
      }
      Same(before, Regular(input.fd)); identities.emplace(name, before);
      if (name == "CURRENT") {
        const std::string current(bytes.bytes.begin(), bytes.bytes.end());
        Need(current.size() >= 16 && current.back() == '\n' && current.rfind("MANIFEST-", 0) == 0 && Digits(current.substr(9, current.size() - 10)));
        manifest=current.substr(0,current.size()-1);
      }
      if (name == "LOG" || name == "LOG.old") continue;
      result.files.push_back({name,gbrowser::SensitiveBytes(std::move(bytes.bytes))});
    }
    Need(identities.count("CURRENT") && identities.count("LOCK") && !manifest.empty() && identities.count(manifest));
    Need(Names(directory) == names);
    for (const auto& [name, before] : identities) {
      struct stat after{}; Need(!fstatat(directory.fd(), name.c_str(), &after, AT_SYMLINK_NOFOLLOW)); Same(before, after);
    }
    state.names = names; state.identities = std::move(identities); state.observed = true; state.Verify();
    result.source_bytes=total; result.source_entries=names.size(); return result;
  } catch (...) { platform_->failed = true; throw; }
}
void ClosedLevelDb::Read(const std::function<void(std::string_view, std::string_view)>& consume) const {
  try {
    Need(static_cast<bool>(consume)); auto image_files=ReadFileImage();
    std::unique_ptr<leveldb::Env> memory(leveldb::NewMemEnv(leveldb::Env::Default()));
    constexpr char image[] = "/starryfish-closed-extension";
    for (const auto& file:image_files.files) {
      if (file.name=="LOCK") continue;
      leveldb::WritableFile* raw=nullptr; Need(memory->NewWritableFile(std::string(image)+'/'+file.name,&raw).ok());
      std::unique_ptr<leveldb::WritableFile> output(raw); const auto& bytes=file.contents.bytes();
      Need(output->Append(leveldb::Slice(reinterpret_cast<const char*>(bytes.data()),bytes.size())).ok() && output->Close().ok());
    }
    leveldb::Options options; options.env = memory.get(); options.create_if_missing = false;
    options.paranoid_checks = true; options.max_open_files = 20;
    leveldb::DB* opened = nullptr; Need(leveldb::DB::Open(options, image, &opened).ok());
    std::unique_ptr<leveldb::DB> database(opened);
    leveldb::ReadOptions read; read.verify_checksums = true; read.fill_cache = false;
    std::unique_ptr<leveldb::Iterator> iterator(database->NewIterator(read));
    size_t count = 0, logical = 0;
    for (iterator->SeekToFirst(); iterator->Valid(); iterator->Next()) {
      Need(++count <= 65536);
      for (const auto size : {iterator->key().size(), iterator->value().size()}) {
        Need(size <= gbrowser::kBackupPayloadLimit - logical); logical += size;
      }
      consume(std::string_view(iterator->key().data(), iterator->key().size()),
              std::string_view(iterator->value().data(), iterator->value().size()));
    }
    Need(iterator->status().ok());
    platform_->Verify();
  } catch (...) { platform_->failed = true; throw; }
}
void ReadClosedLevelDb(const std::filesystem::path& path,
    const std::function<void(std::string_view, std::string_view)>& consume) {
  ClosedLevelDb(path).Read(consume);
}
std::shared_ptr<PrivateDirectory> WriteNewClosedLevelDb(const PrivateDirectory& parent,
    const std::string& leaf, const std::vector<ClosedLevelDbRow>& rows, const std::function<void()>& after_file) {
  Need(!leaf.empty() && leaf.size() <= 128 && leaf != "." && leaf != ".." &&
      leaf.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == leaf.npos);
  parent.Verify(); struct stat existing{};
  Need(fstatat(parent.fd(), leaf.c_str(), &existing, AT_SYMLINK_NOFOLLOW) && errno == ENOENT);
  Need(rows.size() <= 65536); size_t logical = 0; std::set<std::string_view> keys;
  const auto view = [](const gbrowser::SensitiveBytes& bytes) {
    return std::string_view(bytes.bytes().empty() ? "" : reinterpret_cast<const char*>(bytes.bytes().data()), bytes.bytes().size());
  };
  for (const auto& row : rows) {
    for (const auto size : {row.key.bytes().size(), row.value.bytes().size()}) { Need(size <= gbrowser::kBackupPayloadLimit - logical); logical += size; }
    Need(keys.insert(view(row.key)).second);
  }
  std::unique_ptr<leveldb::Env> memory(leveldb::NewMemEnv(leveldb::Env::Default()));
  constexpr char image[] = "/starryfish-new-logical-store";
  leveldb::Options options; options.env = memory.get(); options.create_if_missing = true;
  options.error_if_exists = true; options.paranoid_checks = true; options.max_open_files = 20;
  leveldb::DB* raw = nullptr; Need(leveldb::DB::Open(options, image, &raw).ok());
  std::unique_ptr<leveldb::DB> database(raw); leveldb::WriteBatch batch;
  for (const auto& row : rows) { const auto key = view(row.key), value = view(row.value); batch.Put(leveldb::Slice(key.data(), key.size()), leveldb::Slice(value.data(), value.size())); }
  leveldb::WriteOptions write; write.sync = true; Need(database->Write(write, &batch).ok());
  database.reset(); std::vector<std::string> names; Need(memory->GetChildren(image, &names).ok() && names.size() <= 511);
  std::sort(names.begin(), names.end()); size_t total = 0; std::map<std::string, uint64_t> sizes;
  for (const auto& name : names) {
    Need(DatabaseFile(name)); if (name == "LOG" || name == "LOG.old" || name == "LOCK") continue;
    uint64_t size = 0; Need(memory->GetFileSize(std::string(image) + '/' + name, &size).ok() && size <= kDiskBudget - total);
    total += size; sizes.emplace(name, size);
  }
  Need(sizes.count("CURRENT")); bool created = false;
  try {
    parent.CreateChild(leaf); created = true; auto destination = std::make_shared<PrivateDirectory>(parent.path() / leaf);
    destination->CreateFile("LOCK", "");
    for (const auto& [name, size] : sizes) {
      leveldb::SequentialFile* opened = nullptr; Need(memory->NewSequentialFile(std::string(image) + '/' + name, &opened).ok());
      std::unique_ptr<leveldb::SequentialFile> input(opened); Buffer bytes(size); leveldb::Slice contents;
      Need(input->Read(size, &contents, reinterpret_cast<char*>(bytes.bytes.data())).ok() && contents.size() == size);
      destination->Verify(); File output(openat(destination->fd(), name.c_str(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
      const auto before = Regular(output.fd); size_t at = 0;
      while (at < size) { const auto count = ::write(output.fd, contents.data() + at, size - at); if (count < 0 && errno == EINTR) continue; Need(count > 0); at += count; }
      Need(!fsync(output.fd)); const auto after = Regular(output.fd); struct stat named{};
      Need(before.st_dev == after.st_dev && before.st_ino == after.st_ino && after.st_size == static_cast<off_t>(size) &&
          !fstatat(destination->fd(), name.c_str(), &named, AT_SYMLINK_NOFOLLOW)); Same(after, named);
      Need(!fsync(destination->fd())); destination->Verify(); if (after_file) after_file();
    }
    destination->Verify(); parent.Verify(); return destination;
  } catch (...) { if (created) throw StorageFailure(WriteOutcome::Unknown); throw; }
}
}
