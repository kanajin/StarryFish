#pragma once
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace starryfish::linux_host {
// Directory handle retained by the shared POSIX cache worker. All cache
// operations use the pinned descriptor, never a Chromium profile directory.
class CacheDirectory final {
 public:
  explicit CacheDirectory(const std::filesystem::path& path);
  static std::shared_ptr<CacheDirectory> CreateUnder(const std::filesystem::path& parent, const std::string& name);
  ~CacheDirectory();
  CacheDirectory(const CacheDirectory&) = delete;
  CacheDirectory& operator=(const CacheDirectory&) = delete;
  void Verify() const;
  bool Empty() const { return Entries().empty(); }
  int fd() const { return fd_; }
  const auto& path() const { return path_; }
  std::vector<std::string> Entries() const;
  std::optional<std::string> Read(const std::string& name) const;
  void CreateFile(const std::string& name, const std::string& bytes) const;
 private:
  std::filesystem::path path_;
  int fd_;
};
}  // namespace starryfish::linux_host
