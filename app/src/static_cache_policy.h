#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>
namespace gbrowser::cache {
using Headers = std::vector<std::pair<std::string, std::string>>;
constexpr size_t kBodyLimit = 8 * 1024 * 1024;
constexpr uint64_t kDiskLimit = 10ULL * 1024ULL * 1024 * 1024;
constexpr uint64_t kIdleLimit = 7 * 86400;
struct Request { std::string url, method; Headers headers; };
struct Entry {
  std::string url, headers, body;
  uint64_t stored = 0, expires = 0;
  uint64_t generation = 0;
  size_t expected_length = 0;
};
using DateParser = std::optional<uint64_t> (*)(const std::string&);
bool StaticUrl(const std::string& url);
bool GameDocument(const std::string& url);
bool Eligible(const Request& request);
std::optional<Entry> Admit(const Request& request, int status, const Headers& headers, uint64_t now, DateParser parse_date);
std::string ReplayHeaders(const Entry& entry, uint64_t now);
}
