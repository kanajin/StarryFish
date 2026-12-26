#include "cache_policy.h"
#include <ctime>
#ifdef __APPLE__
#include <xlocale.h>
#else
#include <locale.h>
#endif
namespace starryfish::posix {
std::optional<uint64_t> ParseHttpDate(const std::string& text) {
  if (text.size() != 29) return {};
  std::tm parsed{};
  struct Locale { locale_t value = newlocale(LC_TIME_MASK, "C", nullptr); ~Locale() { if (value) freelocale(value); } } locale;
  if (!locale.value) return {};
  const char* format = "%a, %d %b %Y %H:%M:%S GMT";
  const auto end = strptime_l(text.c_str(), format, &parsed, locale.value);
  if (!end || *end || parsed.tm_year < 70) return {};
  const auto stamp = timegm(&parsed);
  if (stamp < 0) return {};
  char canonical[32]{};
  if (!strftime_l(canonical, sizeof(canonical), format, &parsed, locale.value) || text != canonical) return {};
  return static_cast<uint64_t>(stamp);
}
std::optional<gbrowser::cache::Entry> AdmitCache(const gbrowser::cache::Request& request, int status,
    const gbrowser::cache::Headers& headers, uint64_t now) {
  return gbrowser::cache::Admit(request, status, headers, now, ParseHttpDate);
}
}
