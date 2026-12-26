#pragma once
#include "desktop_settings.h"
#include <filesystem>
#include <optional>
#include <string>

namespace gbrowser::webview {
// Only Gbrowser-owned bounded files under a pinned data parent. It never reads
// Chromium Preferences, cookies or databases. Compare the last loaded bytes
// before atomic replacement; unexpected changes and staging failures retain
// the original file and evidence, rather than silently repairing or retrying.
class UserStateFile {
 public:
  explicit UserStateFile(std::filesystem::path path);
  const std::optional<std::string>& bytes() const { return bytes_; }
  void Save(const std::string& bytes);
 private:
  std::filesystem::path path_;
  std::optional<std::string> bytes_;
};
using starryfish::settings::WindowState;
using starryfish::settings::EncodeDarkAppearance;
using starryfish::settings::DecodeDarkAppearance;
using starryfish::settings::EncodeBrowserLayout;
using starryfish::settings::DecodeBrowserLayout;
using starryfish::settings::EncodeHiddenLoading;
using starryfish::settings::DecodeHiddenLoading;
using starryfish::settings::EncodeWindowState;
using starryfish::settings::DecodeWindowState;
using starryfish::settings::PaneState;
using starryfish::settings::EncodePaneState;
using starryfish::settings::DecodePaneState;
}
