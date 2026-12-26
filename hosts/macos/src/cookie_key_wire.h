#pragma once
#include "cookie_key.h"
#include <chrono>
#include <functional>
#include <sys/types.h>

namespace starryfish::mac::cookie_key {
using Deadline = std::chrono::steady_clock::time_point;
inline Deadline Until() { return std::chrono::steady_clock::now()+std::chrono::seconds(5); }
inline constexpr char kRequest[] = "SFCKEY1\n";
bool Configure(int fd);
bool Transfer(int fd, void* bytes, size_t size, bool writing, Deadline deadline);
bool ParentSocket(int fd, pid_t parent);
// Internal compile-time backend wiring, never selected by the wire request.
int RunWorker(const std::function<bool(pid_t)>& authorize_parent,
              const std::function<CookieKeyResult()>& lookup);
}
