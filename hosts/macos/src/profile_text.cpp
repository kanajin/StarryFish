#include "profile_text.h"
#include <CoreFoundation/CoreFoundation.h>
#include <limits>
#include <stdexcept>
#include <vector>

namespace gbrowser {
namespace {
void Require(bool value) { if (!value) throw std::runtime_error("Invalid Unicode profile text"); }
struct String {
  CFStringRef value;
  String(const void* bytes, size_t length, CFStringEncoding encoding) {
    Require(length <= static_cast<size_t>(std::numeric_limits<int>::max()) - 4);
    // CF treats a leading BOM as encoding metadata; Windows treats it as text.
    std::vector<UInt8> prefixed(encoding == kCFStringEncodingUTF32LE ? 4 : 1, 0);
    prefixed[0] = 'A';
    const auto* data = static_cast<const UInt8*>(bytes);
    prefixed.insert(prefixed.end(), data, data + length);
    auto whole = CFStringCreateWithBytes(nullptr, prefixed.data(), prefixed.size(), encoding, false);
    Require(whole != nullptr);
    value = CFStringCreateWithSubstring(nullptr, whole, CFRangeMake(1, CFStringGetLength(whole) - 1));
    CFRelease(whole);
    Require(value != nullptr);
  }
  ~String() { CFRelease(value); }
  String(const String&) = delete;
  String& operator=(const String&) = delete;
};
template<class Text>
Text Convert(const String& source, CFStringEncoding encoding) {
  const auto range = CFRangeMake(0, CFStringGetLength(source.value));
  CFIndex bytes = 0;
  Require(CFStringGetBytes(source.value, range, encoding, 0, false, nullptr, 0, &bytes) == range.length &&
      bytes >= 0 && bytes % sizeof(typename Text::value_type) == 0);
  Text result(static_cast<size_t>(bytes) / sizeof(typename Text::value_type), 0);
  CFIndex written = 0;
  Require(CFStringGetBytes(source.value, range, encoding, 0, false,
      reinterpret_cast<UInt8*>(result.data()), bytes, &written) == range.length && written == bytes);
  return result;
}
}
static_assert(sizeof(wchar_t) == 4 && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__);
std::wstring Utf8ToWide(const std::string& text) {
  if (text.empty()) return {};
  return Convert<std::wstring>(String(text.data(), text.size(), kCFStringEncodingUTF8), kCFStringEncodingUTF32LE);
}
std::string WideToUtf8(const std::wstring& text) {
  if (text.empty()) return {};
  Require(text.size() <= static_cast<size_t>(std::numeric_limits<int>::max()) / sizeof(wchar_t));
  return Convert<std::string>(String(text.data(), text.size() * sizeof(wchar_t), kCFStringEncodingUTF32LE), kCFStringEncodingUTF8);
}
}
