#include "closed_profile_stores.h"
#include <algorithm>
#include <set>

namespace starryfish::mac {
namespace {
void Need(bool value) { if (!value) throw StorageFailure(); }
}
struct ClosedProfileStores::Platform {
  // Reverse destruction releases DB locks before the catalogue lock.
  std::unique_ptr<ProfileStore> catalogue;
  std::shared_ptr<PrivateDirectory> browser;
  std::vector<std::unique_ptr<ClosedLevelDb>> databases;
  std::vector<std::unique_ptr<ClosedSqlite>> sqlite;
  Profile expected;
  mutable bool failed = false;
  Platform(const std::filesystem::path& root, const Profile& profile,
      const std::vector<std::filesystem::path>& paths, const std::vector<std::filesystem::path>& sqlite_paths) : expected(profile) {
    Need(paths.size() + sqlite_paths.size() > 0 && paths.size() <= 64 && sqlite_paths.size() <= 64 - paths.size()); std::set<std::filesystem::path> unique;
    for (const auto* inventory : {&paths, &sqlite_paths}) for (const auto& path : *inventory) Need(!path.empty() && !path.is_absolute() && path == path.lexically_normal() &&
        path.native().size() <= 8192 && path.native().find('\0') == path.native().npos &&
        path.begin()->native() == "Default" && path.filename() != "Default" && !path.filename().empty() && unique.insert(path).second);
    for (const auto& a : unique) for (const auto& b : unique) if (a != b)
      Need(std::mismatch(a.begin(), a.end(), b.begin(), b.end()).first != a.end());
    catalogue = ProfileStore::OpenExistingReadOnly(root);
    const auto found = std::find_if(catalogue->profiles().begin(), catalogue->profiles().end(), [&](const auto& value) {
      return value.id == expected.id && value.name == expected.name && value.retired == expected.retired;
    });
    Need(found != catalogue->profiles().end());
    browser = std::make_shared<PrivateDirectory>(catalogue->OpenProfile(expected.id)->path() / "Browser");
    for (const auto& path : paths) databases.push_back(std::make_unique<ClosedLevelDb>(browser->path() / path));
    for (const auto& path : sqlite_paths) sqlite.push_back(std::make_unique<ClosedSqlite>(browser->path() / path));
  }
};
ClosedProfileStores::ClosedProfileStores(const std::filesystem::path& root, const Profile& expected,
    const std::vector<std::filesystem::path>& paths, const std::vector<std::filesystem::path>& sqlite_paths)
    : platform_(std::make_unique<Platform>(root, expected, paths, sqlite_paths)) { Check(); }
ClosedProfileStores::~ClosedProfileStores() = default;
void ClosedProfileStores::Check() const {
  try {
    Need(!platform_->failed); platform_->catalogue->CheckReadOnly(); platform_->browser->Verify();
    for (const auto& database : platform_->databases) database->Verify();
    for (const auto& database : platform_->sqlite) database->Verify();
  } catch (...) { platform_->failed = true; throw; }
}
const Profile& ClosedProfileStores::profile() const { Check(); return platform_->expected; }
size_t ClosedProfileStores::size() const { Check(); return platform_->databases.size(); }
const ClosedLevelDb& ClosedProfileStores::store(size_t index) const { Check(); Need(index < platform_->databases.size()); return *platform_->databases[index]; }
size_t ClosedProfileStores::sqlite_size() const { Check(); return platform_->sqlite.size(); }
const ClosedSqlite& ClosedProfileStores::sqlite_store(size_t index) const { Check(); Need(index < platform_->sqlite.size()); return *platform_->sqlite[index]; }
}
