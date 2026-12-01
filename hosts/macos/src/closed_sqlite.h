#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string_view>
#include <vector>

namespace starryfish::mac {
struct ClosedSqliteCell {
  enum class Type { Null, Integer, Real, Text, Blob } type;
  int64_t integer = 0;
  double real = 0;
  std::string_view bytes;
};
// Dedicated, single-threaded reader process only. Retains whole-file POSIX
// locks on the existing main/WAL/SHM/empty-journal files. Never open/close those same inodes
// through SQLite, arbitrary fds or other APIs in this process while held.
// SQLite recovery operates on a bounded private memory VFS, never the source.
// Nonempty rollback journals are refused. This is not a whole-profile capture lease.
// Locks exclude cooperative transactions, not idle open connections. Host exit
// and its catalogue exclusion MUST be established separately by the caller.
class ClosedSqlite {
 public:
  explicit ClosedSqlite(const std::filesystem::path& database);
  ~ClosedSqlite();
  ClosedSqlite(const ClosedSqlite&) = delete;
  ClosedSqlite& operator=(const ClosedSqlite&) = delete;
  // Trusted native single SELECT, with no functions or PRAGMAs. Cell bytes
  // live only during the synchronous callback; consumers own/wipe any copies.
  // inspect_columns runs before stepping, including for an empty result. Its
  // names also have callback-only lifetime and do not authorize a schema.
  void Read(std::string_view sql,
      const std::function<void(const std::vector<ClosedSqliteCell>&)>& consume,
      const std::function<void(const std::vector<std::string_view>&)>& inspect_columns = {}) const;
  void Verify() const;
 private:
  struct Platform;
  std::unique_ptr<Platform> platform_;
};
}
