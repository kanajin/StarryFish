#pragma once
#include "backup.h"
#include <filesystem>
#include <functional>
#include <string_view>
#include <string>
#include <memory>

namespace starryfish::mac {
class PrivateDirectory;
struct ClosedLevelDbRow { gbrowser::SensitiveBytes key, value; };
struct ClosedLevelDbFile { std::string name; gbrowser::SensitiveBytes contents; };
struct ClosedLevelDbImage {
  std::vector<ClosedLevelDbFile> files;
  size_t source_bytes=0, source_entries=0;
};
// Dedicated reader-process handle. Retains the original LOCK until destruction;
// Read/Verify never reopen it. Do not open the same DB through CEF, vendor DB
// APIs or arbitrary fds in this process: closing ANY fd for LOCK releases POSIX
// locks. Same-process duplicate handles through this API are rejected before
// opening another fd. Inherited handles cannot be used after fork.
class ClosedLevelDb {
 public:
  explicit ClosedLevelDb(const std::filesystem::path& directory);
  ~ClosedLevelDb();
  ClosedLevelDb(const ClosedLevelDb&) = delete;
  ClosedLevelDb& operator=(const ClosedLevelDb&) = delete;
  void Read(const std::function<void(std::string_view, std::string_view)>& consume) const;
  // Opaque physical image for a disposable engine-read context, not restore.
  // Retains the original LOCK and inventories all files, including omitted
  // diagnostic LOGs. Does not open LevelDB or assume its comparator/schema.
  // Returned files own/wipe bytes; checksum/semantic validation is separate.
  ClosedLevelDbImage ReadFileImage() const;
  // Checks directory/LOCK identity and the inventory observed by prior reads.
  // Any failed read/check poisons further use, while retaining the lock.
  void Verify() const;
 private:
  struct Platform;
  std::unique_ptr<Platform> platform_;
};
// Internal physical reader for closed Chromium LevelDBs. Dedicated process
// only: POSIX record locks cannot exclude live handles in the same process.
// Holds the existing LOCK, reads a bounded memory image without source writes,
// and verifies the source inventory/identities after decoding. The trusted
// synchronous consumer must copy needed values and bound/wipe its own output.
// This is a single-database read, not a whole-profile capture lease.
void ReadClosedLevelDb(const std::filesystem::path& directory,
    const std::function<void(std::string_view, std::string_view)>& consume);
// Internal reconstruction primitive, not publication or a restore capability.
// Builds a new memory DB from logical rows, then exclusively creates a private
// child directory and ordinary files through pinned fds. Never opens a disk DB
// for writing, overwrites an existing destination or removes failure evidence.
// after_file is a synchronous trusted fault-injection/checkpoint callback.
std::shared_ptr<PrivateDirectory> WriteNewClosedLevelDb(const PrivateDirectory& parent,
    const std::string& leaf, const std::vector<ClosedLevelDbRow>& rows,
    const std::function<void()>& after_file = {});
}
