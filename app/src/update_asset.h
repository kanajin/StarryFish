#pragma once
#include <algorithm>
#include <string>
#include <string_view>

namespace starryfish::update {
constexpr size_t kPackageLimit = 512 * 1024 * 1024;
inline bool IsSha256(std::string_view digest) {
  return digest.size() == 64 && std::all_of(digest.begin(), digest.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  });
}
// Our single-package release workflow emits one shasum record. Do not accept
// alternate paths, duplicate records or a hash copied from release prose.
inline bool MatchesChecksum(std::string_view sums, const std::string& file, const std::string& digest) {
  return !file.empty() && file.find_first_not_of(
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") == std::string::npos &&
      IsSha256(digest) && sums == digest + "  " + file + "\n";
}
inline bool NewerPreview(std::string_view current, std::string_view target) {
  auto stamp = [](std::string_view value) {
    return value.size() == 8 && value.find_first_not_of("0123456789") == std::string_view::npos &&
        value.substr(4, 2) >= "01" && value.substr(4, 2) <= "12" &&
        value.substr(6) >= "01" && value.substr(6) <= "31";
  };
  return stamp(current) && stamp(target) && current < target;
}
}  // namespace starryfish::update
