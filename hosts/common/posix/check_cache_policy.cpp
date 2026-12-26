#include "cache_policy.h"
#include "../../../app/checks/static_cache_contract.h"
#include <iostream>
#include <stdexcept>
int main() {
  const std::string date = "Mon, 19 Oct 2026 00:00:00 GMT";
  auto now = starryfish::posix::ParseHttpDate(date);
  if (!now || *now != 1792368000) throw std::runtime_error("HTTP date parsing failed");
  for (const auto* invalid : {"Tue, 19 Oct 2026 00:00:00 GMT", "Mon, 32 Oct 2026 00:00:00 GMT",
      "Mon, 19 Oct 2026 00:00:00 PST", "Mon, 19 Oct 2026 25:00:00 GMT", "Mon, 19 Oct 2026 00:00:00 GMT extra"})
    if (starryfish::posix::ParseHttpDate(invalid)) throw std::runtime_error("invalid HTTP date accepted");
  gbrowser::cache::RunContract(*now, date, starryfish::posix::AdmitCache, [](bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
  });
  std::cout << "PASS shared public static cache policy and POSIX HTTP dates\n";
}
