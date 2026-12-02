#pragma once
#include <regex>
#include <string>

namespace gbrowser::webview {
// Tarou's UpdateDrawer opens this release ZIP in a new window. Treat the
// gesture as a request to check the official release, never as a download URL.
inline bool TarouReleaseLink(const std::string& url) {
  static const std::regex asset(
      R"(^https://github\.com/Waaatanuki/Chrome-Extension-Tarou/releases/download/([0-9]{1,5}(?:\.[0-9]{1,5}){0,3})/Chrome-Extension-Tarou\.v\1\.zip$)");
  return url.size() <= 180 && std::regex_match(url, asset);
}
}
