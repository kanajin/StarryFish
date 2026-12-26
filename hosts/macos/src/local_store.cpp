#include "local_store.h"
#include "bundled_extensions.h"
#include "../../../app/src/profile_model.h"
#include <CoreFoundation/CoreFoundation.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <set>
#include <sstream>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace starryfish::mac {
namespace {
void Require(bool value) { if (!value) throw StorageFailure(); }
struct File {
  int value;
  ~File() { if (value >= 0) close(value); }
};
void Leaf(const std::string& name) {
  Require(!name.empty() && name.size() <= 128 && name != "." && name != ".." &&
    name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == name.npos);
}
void Regular(int fd) {
  struct stat st{};
  Require(fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 &&
    st.st_uid == getuid() && !(st.st_mode & 077));
}
std::string Token() {
  std::array<unsigned char, 16> random{}; arc4random_buf(random.data(), random.size());
  const char* hex = "0123456789abcdef"; std::string result;
  for (auto ch : random) { result += hex[ch >> 4]; result += hex[ch & 15]; }
  return result;
}
bool Id(const std::string& id) {
  return gbrowser::IsProfileId(id);
}
void Name(const std::string& name) {
  Require(!name.empty() && name.size() <= 128 && name.front() != ' ' && name.back() != ' ' &&
    std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; }));
  auto value = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(name.data()), name.size(), kCFStringEncodingUTF8, false);
  Require(value != nullptr); CFRelease(value);
}
std::string Hex(const std::string& value) {
  const char* hex = "0123456789abcdef"; std::string result;
  for (unsigned char ch : value) { result += hex[ch >> 4]; result += hex[ch & 15]; }
  return result;
}
std::string Unhex(const std::string& value) {
  Require(!value.empty() && value.size() <= 256 && value.size() % 2 == 0 &&
    value.find_first_not_of("0123456789abcdef") == value.npos);
  const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
  std::string result;
  for (size_t i = 0; i < value.size(); i += 2) result += static_cast<char>(digit(value[i]) * 16 + digit(value[i + 1]));
  return result;
}
std::string Encode(const std::vector<Profile>& profiles, const std::string& selected) {
  Require(!profiles.empty() && profiles.size() <= 64 && Id(selected));
  std::set<std::string> ids, names; bool active = false;
  std::string result = "SF-MAC-PROFILES-1\n" + selected + "\n";
  for (const auto& item : profiles) {
    Name(item.name);
    Require(Id(item.id) && ids.insert(item.id).second && names.insert(item.name).second);
    active |= item.id == selected && !item.retired;
    result += item.id + (item.retired ? " 1 " : " 0 ") + Hex(item.name) + "\n";
  }
  Require(active); return result;
}
void Sync(int fd) { Require(!fsync(fd)); }
}
PrivateDirectory::PrivateDirectory(std::filesystem::path path) : PrivateDirectory(std::move(path), true) {}
PrivateDirectory::PrivateDirectory(std::filesystem::path path, bool private_leaf) : private_leaf_(private_leaf), path_(std::move(path)) {
  Require(path_.is_absolute() && path_ == path_.lexically_normal() && path_ != path_.root_path());
  try {
    int root = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC); Require(root >= 0); fds_.push_back(root);
    for (const auto& component : path_.relative_path()) {
      auto name = component.string();
      Require(!name.empty() && name != "." && name != ".." && name.find('\0') == name.npos);
      int next = openat(fds_.back(), name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      Require(next >= 0); fds_.push_back(next); names_.push_back(std::move(name));
    }
    Verify();
  } catch (...) { for (int item : fds_) close(item); throw; }
}
PrivateDirectory::~PrivateDirectory() { for (int item : fds_) close(item); }
std::shared_ptr<PrivateDirectory> PrivateDirectory::OpenOwned(const std::filesystem::path& path) {
  return std::shared_ptr<PrivateDirectory>(new PrivateDirectory(path, false));
}
std::shared_ptr<PrivateDirectory> PrivateDirectory::CreateUnder(const std::filesystem::path& parent, const std::string& leaf) {
  Leaf(leaf);
  PrivateDirectory held(parent, false);
  if (mkdirat(held.fd(), leaf.c_str(), 0700)) Require(errno == EEXIST);
  held.Verify();
  auto result = std::make_shared<PrivateDirectory>(parent / leaf);
  Sync(held.fd()); return result;
}
void PrivateDirectory::Verify() const {
  for (size_t i = 1; i < fds_.size(); ++i) {
    struct stat held{}, current{};
    Require(!fstat(fds_[i], &held) && !fstatat(fds_[i-1], names_[i-1].c_str(), &current, AT_SYMLINK_NOFOLLOW) &&
      S_ISDIR(current.st_mode) && held.st_dev == current.st_dev && held.st_ino == current.st_ino);
    if (i + 1 == fds_.size()) Require(held.st_uid == getuid() && !(held.st_mode & (private_leaf_ ? 077 : 022)));
  }
}
std::vector<std::string> PrivateDirectory::Entries(size_t limit) const {
  Verify();
  int copy = openat(fd(), ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC); Require(copy >= 0);
  DIR* stream = fdopendir(copy); if (!stream) { close(copy); throw StorageFailure(); }
  struct Guard { DIR* stream; ~Guard() { closedir(stream); } } guard{stream};
  std::vector<std::string> result;
  errno = 0;
  while (auto entry = readdir(stream)) {
    const std::string name(entry->d_name);
    if (name != "." && name != "..") { Require(result.size() < limit); result.push_back(name); }
  }
  Require(!errno); Verify(); return result;
}
bool PrivateDirectory::Empty() const { return Entries().empty(); }
void EnsureBundledExtensionIdentity(const PrivateDirectory& profile) {
  const auto id=profile.path().filename().string();
  Require(gbrowser::IsProfileId(id) && profile.Read("owner")=="StarryFish macOS profile v1\n"+id+"\n");
  const std::string expected=std::string("SF-MAC-BUNDLED-EXTENSIONS-1\n")+kZeroOmegaId+'\n'+kScriptsId+'\n';
  Require(!profile.Read("extensions.identity.pending"));
  const auto record=profile.Read("extensions.identity");
  if (record) { Require(*record==expected); return; }
  PrivateDirectory browser(profile.path()/"Browser"); struct stat before{},after{};
  Require(browser.Empty() && !fstat(browser.fd(),&before));
  profile.CreateFile("extensions.identity.pending",expected);
  Require(browser.Empty() && !fstat(browser.fd(),&after) && before.st_dev==after.st_dev && before.st_ino==after.st_ino && before.st_mode==after.st_mode &&
      before.st_uid==after.st_uid && before.st_nlink==after.st_nlink && before.st_size==after.st_size &&
      before.st_mtimespec.tv_sec==after.st_mtimespec.tv_sec && before.st_mtimespec.tv_nsec==after.st_mtimespec.tv_nsec &&
      before.st_ctimespec.tv_sec==after.st_ctimespec.tv_sec && before.st_ctimespec.tv_nsec==after.st_ctimespec.tv_nsec);
  browser.Verify(); profile.Verify();
  Require(!renameatx_np(profile.fd(),"extensions.identity.pending",profile.fd(),"extensions.identity",RENAME_EXCL)); Sync(profile.fd()); profile.Verify();
}
void PrivateDirectory::CreateChild(const std::string& name) const {
  Leaf(name); Verify(); Require(!mkdirat(fd(), name.c_str(), 0700));
  try { Sync(fd()); Verify(); } catch (...) { throw StorageFailure(WriteOutcome::Unknown); }
}
std::optional<std::string> PrivateDirectory::Read(const std::string& name, size_t limit) const {
  Leaf(name); Verify(); File file{openat(fd(), name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK)};
  if (file.value < 0 && errno == ENOENT) return {};
  Regular(file.value);
  struct stat st{}; Require(!fstat(file.value, &st) && st.st_size >= 0 && static_cast<uint64_t>(st.st_size) <= limit);
  std::string result;
  std::array<char, 4096> bytes{};
  for (;;) {
    auto count = read(file.value, bytes.data(), bytes.size());
    if (count < 0 && errno == EINTR) continue;
    Require(count >= 0); if (!count) break;
    Require(result.size() + count <= limit); result.append(bytes.data(), count);
  }
  Regular(file.value); Verify(); return result;
}
void PrivateDirectory::CreateFile(const std::string& name, const std::string& bytes) const {
  Leaf(name); Require(bytes.size() <= 65536); Verify();
  File file{openat(fd(), name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)};
  Require(file.value >= 0);
  try {
    Regular(file.value);
    size_t offset = 0;
    while (offset < bytes.size()) {
      auto count = write(file.value, bytes.data() + offset, bytes.size() - offset);
      if (count < 0 && errno == EINTR) continue;
      Require(count > 0); offset += count;
    }
    Sync(file.value); Sync(fd()); Verify();
  } catch (...) { throw StorageFailure(WriteOutcome::Unknown); }
}
AtomicState::AtomicState(std::shared_ptr<PrivateDirectory> directory, std::string leaf)
    : directory_(std::move(directory)), leaf_(std::move(leaf)), bytes_(directory_->Read(leaf_)) {}
void AtomicState::Save(const std::string& bytes) {
  Require(!failed_ && bytes.size() <= 65536);
  Require(directory_->Read(leaf_) == bytes_);
  const auto staging = ".state-" + Token();
  bool published = false;
  try {
    directory_->CreateFile(staging, bytes);
    Require(directory_->Read(leaf_) == bytes_);
    // No-replace for the first publication; swap preserves the prior entry as evidence.
    Require(!renameatx_np(directory_->fd(), staging.c_str(), directory_->fd(), leaf_.c_str(), bytes_ ? RENAME_SWAP : RENAME_EXCL));
    published = true;
    Sync(directory_->fd());
    Require(directory_->Read(leaf_) == bytes);
    if (bytes_) {
      Require(directory_->Read(staging) == bytes_);
      Require(!unlinkat(directory_->fd(), staging.c_str(), 0));
      Sync(directory_->fd());
    }
    directory_->Verify(); bytes_ = bytes;
  } catch (...) { failed_ = true; throw StorageFailure(published ? WriteOutcome::Unknown : WriteOutcome::Rejected); }
}
ProfileStore::ProfileStore(const std::filesystem::path& root) : ProfileStore(root, false) {}
std::unique_ptr<ProfileStore> ProfileStore::OpenExistingReadOnly(const std::filesystem::path& root) {
  return std::unique_ptr<ProfileStore>(new ProfileStore(root, true));
}
ProfileStore::ProfileStore(const std::filesystem::path& root, bool read_only)
    : root_(std::make_shared<PrivateDirectory>(root)), read_only_(read_only), owner_pid_(getpid()) {
  const std::string marker = "StarryFish macOS profiles v1\n";
  if (!root_->Read("owner")) {
    Require(!read_only_ && root_->Empty()); root_->CreateFile("owner", marker);
  }
  Require(root_->Read("owner") == marker);
  // Hold an exclusive owner lock for the catalogue's entire lifetime.
  lock_ = openat(root_->fd(), "catalogue.lock", O_RDWR | (read_only_ ? 0 : O_CREAT) | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
  try {
    Regular(lock_); Require(!flock(lock_, LOCK_EX | LOCK_NB));
    if (read_only_) { struct stat held{}; Require(!fstat(lock_, &held) && held.st_size == 0); }
    struct stat st{};
    if (fstatat(root_->fd(), "Profiles", &st, AT_SYMLINK_NOFOLLOW)) {
      Require(!read_only_ && errno == ENOENT); root_->CreateChild("Profiles");
    }
    profiles_root_ = std::make_shared<PrivateDirectory>(root / "Profiles");
    state_ = std::make_unique<AtomicState>(root_, "profiles.state");
    if (!state_->bytes()) {
      Require(!read_only_ && profiles_root_->Empty()); Create("默认资料");
    } else {
      std::istringstream in(*state_->bytes()); std::string header;
      Require(bool(std::getline(in, header)) && header == "SF-MAC-PROFILES-1" && bool(std::getline(in, selected_)));
      for (std::string line; std::getline(in, line);) {
        Require(profiles_.size() < 64); std::istringstream row(line);
        std::string id, retired, name, extra;
        Require(bool(row >> id >> retired >> name) && !(row >> extra) && (retired == "0" || retired == "1"));
        profiles_.push_back({id, Unhex(name), retired == "1"});
      }
      Require(Encode(profiles_, selected_) == *state_->bytes());
      for (const auto& profile : profiles_) OpenProfile(profile.id);
    }
    if (read_only_) CheckReadOnly();
  } catch (...) { if (lock_ >= 0) close(lock_); lock_ = -1; throw; }
}
ProfileStore::~ProfileStore() { if (lock_ >= 0) close(lock_); }
void ProfileStore::CheckCleanup(const PrivateDirectory& root) const {
  Require(!read_only_ && root.path()==root_->path()); CheckCatalogue();
}
void ProfileStore::CheckReadOnly() const {
  Require(read_only_ && owner_pid_ == getpid()); CheckCatalogue();
}
void ProfileStore::CheckCatalogue() const {
  Require(!preparing_);root_->Verify();profiles_root_->Verify();
  Require(root_->Read("owner")=="StarryFish macOS profiles v1\n" && root_->Read("profiles.state")==state_->bytes());
  Regular(lock_);struct stat held{},named{};
  Require(!fstat(lock_,&held) && !fstatat(root_->fd(),"catalogue.lock",&named,AT_SYMLINK_NOFOLLOW) && held.st_dev==named.st_dev && held.st_ino==named.st_ino);
  Require(!read_only_ || held.st_size == 0);
  std::set<std::string> expected;for(const auto& profile:profiles_){OpenProfile(profile.id);expected.insert(profile.id);}
  const auto entries=profiles_root_->Entries(64);Require(std::set<std::string>(entries.begin(),entries.end())==expected);
}
const Profile& ProfileStore::Find(const std::string& id) const {
  auto found = std::find_if(profiles_.begin(), profiles_.end(), [&](const Profile& p) { return p.id == id; });
  Require(found != profiles_.end()); return *found;
}
std::shared_ptr<PrivateDirectory> ProfileStore::OpenProfile(const std::string& id) const {
  Require(!read_only_ || owner_pid_ == getpid());
  Find(id); profiles_root_->Verify();
  auto directory = std::make_shared<PrivateDirectory>(profiles_root_->path() / id);
  Require(directory->Read("owner") == "StarryFish macOS profile v1\n" + id + "\n");
  PrivateDirectory browser(directory->path() / "Browser");
  return directory;
}
void ProfileStore::Save(std::vector<Profile> next, const std::string& selected) {
  Require(!read_only_ && !preparing_);
  const auto bytes = Encode(next, selected);
  root_->Verify(); profiles_root_->Verify(); state_->Save(bytes);
  profiles_ = std::move(next); selected_ = selected;
}
Profile ProfileStore::NewProfile(const std::string& name) const {
  Require(!read_only_ && !preparing_); Name(name); Require(profiles_.size() < 64);
  Profile profile{"p-" + Token(), name, false};
  auto next = profiles_; next.push_back(profile);
  Encode(next, selected_.empty() ? profile.id : selected_);
  return profile;
}
std::string ProfileStore::Create(const std::string& name) {
  const auto profile = NewProfile(name); const auto& id = profile.id;
  auto next = profiles_; next.push_back(profile);
  const auto selected = selected_.empty() ? id : selected_;
  profiles_root_->CreateChild(id);
  auto directory = std::make_shared<PrivateDirectory>(profiles_root_->path() / id);
  directory->CreateFile("owner", "StarryFish macOS profile v1\n" + id + "\n");
  directory->CreateChild("Browser");
  Save(std::move(next), selected); return id;
}
void ProfileStore::Rename(const std::string& id, const std::string& name) {
  Find(id); auto next = profiles_; for (auto& p : next) if (p.id == id) p.name = name;
  Save(std::move(next), selected_);
}
void ProfileStore::Activate(const std::string& id) {
  Require(!Find(id).retired);
  auto profile = OpenProfile(id);
  const auto required = profile->Read("components.required");
  if (required) Require(*required=="SF-IMPORT-1\n" && profile->Read("components.verified")==required);
  Save(profiles_, id);
}
void ProfileStore::Retire(const std::string& id) {
  Require(!Find(id).retired && id != selected_); auto next = profiles_;
  for (auto& p : next) if (p.id == id) p.retired = true;
  Save(std::move(next), selected_); // Logical recycling never touches Chromium files.
}
void ProfileStore::Restore(const std::string& id) {
  Require(Find(id).retired); OpenProfile(id); auto next = profiles_;
  for (auto& p : next) if (p.id == id) p.retired = false;
  Save(std::move(next), selected_);
}
}
