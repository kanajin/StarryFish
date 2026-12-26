#pragma once
#include <array>
#include <charconv>
#include <optional>
#include <string_view>

namespace starryfish::browser {
// Chrome extension versions have one to four unsigned 16-bit parts.
// Trailing zeroes have no ordering significance. No implicit version downgrade.
using ExtensionVersion = std::array<unsigned, 4>;
inline std::optional<ExtensionVersion> ParseExtensionVersion(std::string_view text) {
  if (text.empty() || text.size() > 23) return {};
  ExtensionVersion result{};
  for (auto& part : result) {
    const auto dot = text.find('.');
    const auto digits = text.substr(0, dot);
    if (digits.empty() || digits.size() > 5 || (digits.size() > 1 && digits.front() == '0')) return {};
    auto end = digits.data() + digits.size();
    const auto parsed = std::from_chars(digits.data(), end, part);
    if (parsed.ec != std::errc{} || parsed.ptr != end || part > 65535) return {};
    if (dot == text.npos) {
      if (result == ExtensionVersion{}) return {};
      return result;
    }
    text.remove_prefix(dot + 1);
  }
  return {};
}
}  // namespace starryfish::browser
