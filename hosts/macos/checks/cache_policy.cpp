#include "cache_policy.h"
#include "../../../app/checks/static_cache_contract.h"
#include <iostream>
#include <stdexcept>
int main() {
  const std::string date = "Mon, 19 Oct 2026 00:00:00 GMT";
  auto now = starryfish::mac::ParseHttpDate(date);
  if (!now || *now != 1792368000) throw std::runtime_error("HTTP date parsing failed");
  for (const auto* invalid : {"Tue, 19 Oct 2026 00:00:00 GMT", "Mon, 32 Oct 2026 00:00:00 GMT",
      "Mon, 19 Oct 2026 00:00:00 PST", "Mon, 19 Oct 2026 25:00:00 GMT", "Mon, 19 Oct 2026 00:00:00 GMT extra"})
    if (starryfish::mac::ParseHttpDate(invalid)) throw std::runtime_error("invalid HTTP date accepted");
  gbrowser::cache::RunContract(*now, date, starryfish::mac::AdmitCache, [](bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
  });
  std::cout << "PASS shared public static cache policy and macOS HTTP dates\n";
}
