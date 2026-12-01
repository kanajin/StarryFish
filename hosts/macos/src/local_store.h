#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace gbrowser { class NewProfileStage; }

namespace starryfish::mac {
class PrivateDirectory;
// Caller retains the catalogue lock. Adopt only an empty Browser directory;
// unknown legacy data or interrupted identity preparation is never relabelled.
void EnsureBundledExtensionIdentity(const PrivateDirectory& profile);
enum class WriteOutcome { Rejected, Unknown };
class StorageFailure : public std::runtime_error {
 public:
  explicit StorageFailure(WriteOutcome outcome = WriteOutcome::Rejected)
      : std::runtime_error("Local data could not be verified; existing data retained"), outcome(outcome) {}
  WriteOutcome outcome;
};
// Pins each ancestor without following links. Verify before path-based CEF use.
// This is not a sandbox against arbitrary code already running as this user.
class PrivateDirectory {
 public:
  explicit PrivateDirectory(std::filesystem::path path);
  // Explicitly chosen export/import parents may be readable by other users,
  // but must remain owned by this user and not writable by other users.
  static std::shared_ptr<PrivateDirectory> OpenOwned(const std::filesystem::path& path);
  static std::shared_ptr<PrivateDirectory> CreateUnder(const std::filesystem::path& parent, const std::string& leaf);
  ~PrivateDirectory();
  PrivateDirectory(const PrivateDirectory&) = delete;
  PrivateDirectory& operator=(const PrivateDirectory&) = delete;
  void Verify() const;
  bool Empty() const;
  int fd() const { return fds_.back(); }
  const std::filesystem::path& path() const { return path_; }
  void CreateChild(const std::string& leaf) const;
  std::optional<std::string> Read(const std::string& leaf, size_t limit = 65536) const;
  void CreateFile(const std::string& leaf, const std::string& bytes) const;
  std::vector<std::string> Entries(size_t limit = 240000) const;
 private:
  PrivateDirectory(std::filesystem::path path, bool private_leaf);
  bool private_leaf_ = true;
  std::filesystem::path path_;
  std::vector<int> fds_;
  std::vector<std::string> names_;
};
class AtomicState {
 public:
  AtomicState(std::shared_ptr<PrivateDirectory> directory, std::string leaf);
  const std::optional<std::string>& bytes() const { return bytes_; }
  void Save(const std::string& bytes);
 private:
  std::shared_ptr<PrivateDirectory> directory_;
  std::string leaf_;
  std::optional<std::string> bytes_;
  bool failed_ = false;
};
struct Profile {
  std::string id, name;
  bool retired = false;
};
class ProfileStore {
 public:
  // Caller creates a private root in Application Support; unknown nonempty roots fail closed.
  explicit ProfileStore(const std::filesystem::path& root);
  // Existing catalogue only: no creation/repair, mutation or cleanup authority.
  // Holds the same exclusive application catalogue lock until destruction.
  static std::unique_ptr<ProfileStore> OpenExistingReadOnly(const std::filesystem::path& root);
  ~ProfileStore();
  const std::vector<Profile>& profiles() const { return profiles_; }
  const std::string& selected() const { return selected_; }
  std::string Create(const std::string& name);
  // Trusted synchronous logical restoration only; preserves current selection.
  // Failed staging remains on disk and is never discovered as a usable profile.
  std::string CreatePrepared(const std::string& name,
      const std::function<void(gbrowser::NewProfileStage&)>& prepare,
      const std::function<bool(const gbrowser::NewProfileStage&)>& verify);
  void Rename(const std::string& id, const std::string& name);
  void Activate(const std::string& id);
  void Retire(const std::string& id);
  void Restore(const std::string& id);
  std::shared_ptr<PrivateDirectory> OpenProfile(const std::string& id) const;
  // Closed-browser cleanup only; retains the catalogue lock for the caller.
  void CheckCleanup(const PrivateDirectory& root) const;
  void CheckReadOnly() const;
 private:
  ProfileStore(const std::filesystem::path& root, bool read_only);
  void CheckCatalogue() const;
  void Save(std::vector<Profile> next, const std::string& selected);
  Profile NewProfile(const std::string& name) const;
  const Profile& Find(const std::string& id) const;
  std::shared_ptr<PrivateDirectory> root_, profiles_root_;
  std::unique_ptr<AtomicState> state_;
  std::vector<Profile> profiles_;
  std::string selected_;
  int lock_ = -1;
  bool preparing_ = false;
  const bool read_only_;
  const int owner_pid_;
};
}
