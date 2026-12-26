#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace starryfish::linux_host {
struct PagePreferences {
  bool dual = false, moba = false, menu = false, bookmarks = true, translation = true;
  static constexpr std::string_view kFormat = "SF-LINUX-PAGES-1\n";
  std::string Encode() const {
    std::string bytes(kFormat);
    for (bool flag : {dual, moba, menu, bookmarks, translation}) bytes.push_back(flag ? '1' : '0');
    return bytes + '\n';
  }
  static std::optional<PagePreferences> Decode(std::string_view bytes) {
    if (bytes.size() != kFormat.size() + 6 || bytes.substr(0, kFormat.size()) != kFormat ||
        bytes.back() != '\n') return {};
    auto fields = bytes.substr(kFormat.size(), 5);
    if (fields.find_first_not_of("01") != fields.npos) return {};
    return PagePreferences{fields[0] == '1', fields[1] == '1', fields[2] == '1',
                           fields[3] == '1', fields[4] == '1'};
  }
};
}  // namespace starryfish::linux_host
