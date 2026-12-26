#include "static_cache_policy.h"
#include <algorithm>
#include <cstring>
#include <sstream>
namespace gbrowser::cache {
namespace {
std::string Lower(std::string text) {
  for (auto& c : text) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  return text;
}
std::string Trimmed(std::string s) {
  const auto first = s.find_first_not_of(" \t"), last = s.find_last_not_of(" \t");
  return first == s.npos ? "" : s.substr(first, last - first + 1);
}
std::string Header(const Headers& headers, const std::string& name) {
  std::string result;
  for (const auto& h : headers) if (Lower(h.first) == name) {
    if (!result.empty()) result += ',';
    result += Trimmed(h.second);
  }
  return result;
}
bool Has(const Headers& headers, const std::string& name) {
  return std::any_of(headers.begin(), headers.end(), [&](const auto& h) { return Lower(h.first) == name; });
}
std::optional<uint64_t> Number(const std::string& text) {
  if (text.empty() || text.size() > 12) return {};
  uint64_t n = 0;
  for (char c : text) { if (c < '0' || c > '9') return {}; n = n * 10 + c - '0'; }
  return n;
}
}
bool StaticUrl(const std::string& url) {
  if (url.size() > 4096 || url.compare(0, 8, "https://") != 0) return false;
  const auto start = url.find('/', 8);
  if (start == url.npos) return false;
  const auto host = url.substr(8, start - 8);
  if (host != "prd-game-a-granbluefantasy.akamaized.net" && host != "game.granbluefantasy.jp" && host != "gbf.game.mbga.jp") return false;
  auto path = url.substr(start);
  if (path.compare(0, 8, "/assets/") != 0 && path.compare(0, 11, "/assets_en/") != 0) return false;
  // No URL normalization or query stripping: versioned URLs remain distinct.
  // Queries are restricted to public asset versions, never account tokens.
  const auto query = path.find('?');
  if (query != path.npos) {
    auto version = path.substr(query + 1); path.resize(query);
    for (const auto* prefix : {"v=", "ver=", "version=", "t="})
      if (version.compare(0, strlen(prefix), prefix) == 0) { version.erase(0, strlen(prefix)); break; }
    if (version.empty() || version.size() > 64 || version.find_first_not_of("0123456789abcdefABCDEF._-") != version.npos) return false;
  }
  if (path.find("..") != path.npos || path.find("//") != path.npos ||
      path.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/_-.") != path.npos) return false;
  const auto dot = path.rfind('.'); if (dot == path.npos) return false;
  const auto extension = Lower(path.substr(dot));
  for (const auto* allowed : {".png", ".jpg", ".jpeg", ".webp", ".gif", ".js", ".css", ".woff", ".woff2", ".mp3", ".ogg"})
    if (extension == allowed) return true;
  return false;
}
bool GameDocument(const std::string& url) {
  for (const auto* prefix : {"https://game.granbluefantasy.jp/", "https://gbf.game.mbga.jp/"})
    if (url.compare(0, strlen(prefix), prefix) == 0) return true;
  return false;
}
bool Eligible(const Request& r) {
  if (r.method != "GET" || !StaticUrl(r.url)) return false;
  for (const auto* h : {"authorization", "proxy-authorization", "cookie", "range", "if-range", "if-none-match", "if-modified-since", "cache-control", "pragma"})
    if (Has(r.headers, h)) return false;
  return true;
}
std::optional<Entry> Admit(const Request& request, int status, const Headers& headers, uint64_t now, DateParser parse_date) {
  if (!Eligible(request) || status != 200) return {};
  for (const auto* h : {"set-cookie", "set-cookie2", "vary", "content-range", "content-disposition", "www-authenticate", "pragma"})
    if (Has(headers, h)) return {};
  const auto encoding = Lower(Header(headers, "content-encoding"));
  if (!encoding.empty() && encoding != "identity") return {}; // GetContent compression representation is not assumed.
  const auto mime = Lower(Header(headers, "content-type"));
  bool type = false;
  for (const auto* prefix : {"image/png", "image/jpeg", "image/webp", "image/gif", "text/css", "text/javascript", "application/javascript", "font/woff", "font/woff2", "application/font-woff", "audio/mpeg", "audio/ogg"})
    if (mime == prefix || mime.compare(0, strlen(prefix) + 1, std::string(prefix) + ";") == 0) type = true;
  if (!type) return {};
  const auto path = request.url.substr(0, request.url.find('?'));
  const auto suffix = Lower(path.substr(path.rfind('.')));
  if ((suffix == ".js" && mime.find("javascript") == mime.npos) ||
      (suffix == ".css" && mime.compare(0, 8, "text/css") != 0) ||
      ((suffix == ".png" || suffix == ".jpg" || suffix == ".jpeg" || suffix == ".webp" || suffix == ".gif") && mime.compare(0, 6, "image/") != 0) ||
      ((suffix == ".woff" || suffix == ".woff2") && mime.find("woff") == mime.npos) ||
      ((suffix == ".mp3" || suffix == ".ogg") && mime.compare(0, 6, "audio/") != 0)) return {};
  const auto length = Number(Header(headers, "content-length"));
  if (!length || !*length || *length > kBodyLimit) return {};
  std::optional<uint64_t> ttl, shared_ttl; bool is_public = false;
  std::istringstream directives(Lower(Header(headers, "cache-control"))); std::string directive;
  while (std::getline(directives, directive, ',')) {
    directive = Trimmed(directive);
    if (directive == "public") is_public = true;
    if (directive.compare(0, 8, "no-cache") == 0 || directive.compare(0, 8, "no-store") == 0 || directive.compare(0, 7, "private") == 0) return {};
    if (directive.compare(0, 8, "max-age=") == 0) {
      if (ttl) return {};
      ttl = Number(directive.substr(8));
      if (!ttl) return {};
    }
    if (directive.compare(0, 9, "s-maxage=") == 0) {
      if (shared_ttl) return {};
      shared_ttl = Number(directive.substr(9));
      if (!shared_ttl) return {};
    }
  }
  if (shared_ttl) ttl = shared_ttl;
  const auto date = parse_date(Header(headers, "date"));
  const auto age = Has(headers, "age") ? Number(Header(headers, "age")) : std::optional<uint64_t>(0);
  if (!is_public || !ttl || !date || !age || *date > now + 300) return {};
  const auto elapsed = (std::max)(*age, now > *date ? now - *date : 0);
  if (*ttl <= elapsed) return {};
  Entry result; result.url = request.url; result.stored = now;
  result.expected_length = static_cast<size_t>(*length);
  result.expires = now + (std::min)(*ttl - elapsed, uint64_t{7 * 86400});
  for (const auto& header : headers) {
    const auto name = Lower(header.first);
    if (name.empty() || name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_") != name.npos ||
        header.second.find_first_of("\r\n\0", 0, 3) != header.second.npos) return {};
    for (unsigned char c : header.second) if (c < 32 && c != '\t') return {};
    if (name == "content-length" || name == "content-encoding" || name == "cache-control" || name == "age" ||
        name == "connection" || name == "transfer-encoding" || name == "keep-alive" || name == "trailer" || name == "upgrade") continue;
    result.headers += header.first + ": " + header.second + "\r\n";
  }
  if (result.headers.size() > 16384) return {};
  return result;
}
std::string ReplayHeaders(const Entry& entry, uint64_t now) {
  if (now < entry.stored || now >= entry.expires) return {};
  // Do not create another independent freshness window in Chromium's disk cache.
  return entry.headers + "Cache-Control: no-store\r\nContent-Length: " + std::to_string(entry.body.size()) + "\r\n";
}
}
