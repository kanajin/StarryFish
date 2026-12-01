#pragma once
#include "static_cache_policy.h"
namespace starryfish::mac {
std::optional<uint64_t> ParseHttpDate(const std::string& text);
std::optional<gbrowser::cache::Entry> AdmitCache(const gbrowser::cache::Request& request, int status,
    const gbrowser::cache::Headers& headers, uint64_t now);
}
