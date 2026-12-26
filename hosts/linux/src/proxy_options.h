#pragma once
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace starryfish::linux_host {
struct ProxyOption {
  std::string name, mode, endpoint, bypass;
  bool operator==(const ProxyOption&) const = default;
};
std::vector<ProxyOption> ImportOptions(const std::string& bytes);

// UI thread, one instance per request context. No automatic replay if the
// previous write was interrupted between the intent and the verified result.
class ProxyOptions {
 public:
  using Operation = std::function<bool(const ProxyOption&)>;
  ProxyOptions(const std::filesystem::path& config, const std::string& presets);
  bool Restore(const Operation& write, const Operation& matches);
  bool Select(size_t index, const Operation& write, const Operation& matches);
  bool Import();
  const auto& items() const { return options_; }
  int Current(const Operation& matches) const;
  bool writable() const { return writable_; }
  bool uncertain() const { return uncertain_; }
 private:
  std::filesystem::path config_;
  std::vector<ProxyOption> options_;
  std::optional<ProxyOption> selected_;
  bool busy_ = false, writable_ = true, uncertain_ = false;
};
}  // namespace starryfish::linux_host
