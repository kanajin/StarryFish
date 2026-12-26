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
// The first preview of a day retains its original YYYYMMDD tag. Later
// releases use .02 through .99, so lexical order is also release order.
inline bool ValidPreviewStamp(std::string_view value) {
  constexpr auto digits = "0123456789";
  if (value.size() == 11) {
    const auto revision = value.substr(9);
    if (value[8] != '.' || revision.find_first_not_of(digits) != value.npos || revision < "02") return false;
    value = value.substr(0,8);
  }
  if (value.size() != 8 || value.find_first_not_of(digits) != value.npos) return false;
  const auto pair = [value](size_t at) { return 10*(value[at]-'0') + (value[at+1]-'0'); };
  const int year = 100*pair(0)+pair(2), month = pair(4), day = pair(6);
  if (!year || month < 1 || month > 12 || day < 1) return false;
  constexpr int days[] = {0,31,28,31,30,31,30,31,31,30,31,30,31};
  const bool leap = year%4 == 0 && (year%100 != 0 || year%400 == 0);
  return day <= days[month] + (month == 2 && leap);
}
inline bool NewerPreview(std::string_view current, std::string_view target) {
  return ValidPreviewStamp(current) && ValidPreviewStamp(target) && current < target;
}
}  // namespace starryfish::update
