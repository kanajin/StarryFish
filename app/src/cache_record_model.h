#pragma once
#include "static_cache_policy.h"
#include <sstream>
#include <stdexcept>
#include <string_view>
namespace gbrowser::cache {
inline void RecordRequire(bool value) {if(!value) throw std::runtime_error("static cache record invalid");}
template<class Hash> std::string EncodeRecord(const Entry& e,Hash digest) {
  const auto payload = std::to_string(e.stored) + " " + std::to_string(e.expires) + " " + std::to_string(e.url.size()) + " " +
      std::to_string(e.headers.size()) + " " + std::to_string(e.body.size()) + "\n" + e.url + e.headers + e.body;
  return "STARRYFISH-CACHE-1\n" + digest(payload) + "\n" + payload;
}
template<class Hash> Entry DecodeRecord(const std::string& bytes,Hash digest) {
  constexpr std::string_view magic = "STARRYFISH-CACHE-1\n";
  const auto separator = magic.size() + 64;
  RecordRequire(bytes.compare(0, magic.size(), magic) == 0 && bytes.size() > separator + 1 && bytes[separator] == '\n');
  const auto payload = bytes.substr(separator + 1); RecordRequire(digest(payload) == bytes.substr(magic.size(), 64));
  const auto newline = payload.find('\n'); RecordRequire(newline != payload.npos && newline < 150);
  std::istringstream fields(payload.substr(0, newline)); Entry e; size_t u = 0, h = 0, b = 0;
  RecordRequire(static_cast<bool>(fields >> e.stored >> e.expires >> u >> h >> b) && u <= 4096 && h <= 16384 && b > 0 && b <= kBodyLimit &&
      newline + 1 + u + h + b == payload.size());
  auto offset = newline + 1; e.url = payload.substr(offset, u); offset += u;
  e.headers = payload.substr(offset, h); offset += h; e.body = payload.substr(offset, b);
  RecordRequire(StaticUrl(e.url) && e.expires > e.stored && e.expires - e.stored <= 7 * 86400 && EncodeRecord(e,digest) == bytes);
  return e;
}
}
