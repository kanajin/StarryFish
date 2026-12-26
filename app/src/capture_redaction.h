#pragma once
#include <algorithm>
#include <cctype>
#include <string>
namespace gbrowser::capture {
inline std::string Lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  return text;
}
inline bool Sensitive(const std::string& name) {
  auto key = Lower(name);
  key.erase(std::remove_if(key.begin(), key.end(), [](unsigned char ch) { return !std::isalnum(ch); }), key.end());
  for (const auto* part : {"token", "session", "password", "passwd", "secret", "credential", "signature", "cookie", "authorization", "apikey", "csrf", "xsrf"})
    if (key.find(part) != std::string::npos) return true;
  return key == "auth" || key == "sid" || key == "sig";
}
inline std::string DecodeName(const std::string& value) {
  std::string decoded;
  auto hex = [](char ch) -> int {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
  };
  for (size_t index = 0; index < value.size(); ++index) {
    if (value[index] == '%' && index + 2 < value.size() && hex(value[index + 1]) >= 0 && hex(value[index + 2]) >= 0) {
      decoded += static_cast<char>(hex(value[index + 1]) * 16 + hex(value[index + 2])); index += 2;
    } else decoded += value[index] == '+' ? ' ' : value[index];
  }
  return decoded;
}
inline std::string RedactPairs(const std::string& input, bool& redacted) {
  std::string output;
  size_t begin = 0;
  while (begin <= input.size()) {
    const auto end = input.find_first_of("&;", begin);
    const auto pair = input.substr(begin, end == std::string::npos ? end : end - begin);
    const auto equals = pair.find('=');
    const auto key = pair.substr(0, equals);
    if (Sensitive(DecodeName(DecodeName(key)))) { output += key + "=[REDACTED]"; redacted = true; }
    else output += pair;
    if (end == std::string::npos) break;
    output += input[end]; begin = end + 1;
  }
  return output;
}
inline std::string RedactUrl(std::string url, bool& redacted) {
  if (Lower(url.substr(0, 5)) == "data:") { redacted = true; return "data:[REDACTED]"; }
  const auto authority = url.find("://");
  if (authority != std::string::npos) {
    const auto end = url.find_first_of("/?#", authority + 3);
    const auto at = url.find('@', authority + 3);
    if (at != std::string::npos && (end == std::string::npos || at < end)) {
      url.replace(authority + 3, at - authority - 3, "[REDACTED]"); redacted = true;
    }
  }
  const auto fragment = url.find('#');
  if (fragment != std::string::npos) {
    const auto suffix = RedactPairs(url.substr(fragment + 1), redacted);
    url = url.substr(0, fragment + 1) + suffix;
  }
  const auto query = url.find('?');
  if (query != std::string::npos) {
    const auto end = url.find('#', query);
    url = url.substr(0, query + 1) + RedactPairs(url.substr(query + 1, end == std::string::npos ? end : end - query - 1), redacted) +
        (end == std::string::npos ? "" : url.substr(end));
  }
  return url;
}
}
