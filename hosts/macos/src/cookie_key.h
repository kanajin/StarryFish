#pragma once
#include "backup.h"
#include <filesystem>
#include <optional>

namespace starryfish::mac {
enum class CookieKeyStatus : unsigned char { Available, Missing, AuthorizationRequired, Unavailable, TimedOut };
struct CookieKeyResult {
  CookieKeyStatus status = CookieKeyStatus::Unavailable;
  std::optional<gbrowser::SensitiveBytes> password;
};
// Trusted native worker path only, pinned/validated by the caller's bundle
// policy. No paths, service names or timeouts from backups or web content.
// A fresh unnamed socket transfers at most 1024 secret bytes, never argv,
// environment, stdout or a file. Reaps the exact worker; five-second deadline.
// Caller must own child reaping; no concurrent waitpid(-1) or SIGCHLD auto-reap.
// Not yet connected to product capture or an authorization UI.
CookieKeyResult RequestCookiePassword(const std::filesystem::path& trusted_worker);
}
