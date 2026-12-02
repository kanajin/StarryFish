#pragma once
#include <windows.h>
#include <winrt/base.h>
#include <filesystem>
#include <optional>
#include <string>

namespace gbrowser::webview {
// Shared with Integration.BrowserUpdateIdentity. The registered identity can
// only name a content-addressed setup in this installation's maintenance cache.
std::string DecodeBrowserUpdateIdentity(const std::filesystem::path& root, BYTE* bytes, DWORD size);

class BrowserUpdateProcess {
 public:
  void Start(const std::filesystem::path& root, const std::filesystem::path& installation_state, bool tarou);
  bool Ready() const;
  bool AcceptClose() const;
  void Cancel() const;
  std::optional<DWORD> ExitCode() const;
  bool tarou() const { return tarou_; }
 private:
  winrt::handle process_, ready_, accepted_, cancelled_;
  bool tarou_ = false;
};
}
