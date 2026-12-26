#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace gbrowser {
struct PageFeatures {
  bool bookmarks = true;
  bool translation = true;

  std::string Encode() const { return {bookmarks ? '1' : '0', translation ? '1' : '0'}; }
  static std::optional<PageFeatures> Decode(std::string_view bytes) {
    if (bytes.size() != 2 || bytes.find_first_not_of("01") != bytes.npos) return {};
    return PageFeatures{bytes[0] == '1', bytes[1] == '1'};
  }
  bool operator==(const PageFeatures& other) const {
    return bookmarks == other.bookmarks && translation == other.translation;
  }
};
}  // namespace gbrowser
