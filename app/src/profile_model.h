#pragma once
#include <algorithm>
#include <string>

namespace gbrowser {
struct Profile { std::string id; std::wstring name; };
inline bool IsProfileId(const std::string& id) {
  return id.size() == 34 && id.substr(0, 2) == "p-" &&
    std::all_of(id.begin() + 2, id.end(), [](char c) {
      return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}
}
