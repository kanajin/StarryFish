#pragma once
#include "closed_leveldb.h"
#include "closed_sqlite.h"
#include "local_store.h"

namespace starryfish::mac {
// Native, trusted LevelDB/SQLite inventories beneath an existing Browser.
// Acquires the read-only catalogue and ALL DB locks before exposing any store,
// retains them through Check()/reads until destruction. Dedicated reader
// process only; never run CEF or open source DBs through other APIs here.
// Use synchronously on one reader thread.
// SQLite file locks are not a host-exit proof: idle NORMAL-mode connections
// need hold no POSIX lock. Establish complete host shutdown before capture.
// Not a complete profile inventory, credential projection or BackupCaptureLease:
// Cookie interpretation, other storage families and full host shutdown remain separate
// requirements. Never take paths/capabilities from a backup or page declaration.
class ClosedProfileStores {
 public:
  ClosedProfileStores(const std::filesystem::path& root, const Profile& expected,
      const std::vector<std::filesystem::path>& relative_databases,
      const std::vector<std::filesystem::path>& relative_sqlite = {});
  ~ClosedProfileStores();
  ClosedProfileStores(const ClosedProfileStores&) = delete;
  ClosedProfileStores& operator=(const ClosedProfileStores&) = delete;
  const Profile& profile() const;
  size_t size() const;
  const ClosedLevelDb& store(size_t index) const;
  size_t sqlite_size() const;
  const ClosedSqlite& sqlite_store(size_t index) const;
  void Check() const;
 private:
  struct Platform;
  std::unique_ptr<Platform> platform_;
};
}
