#pragma once
#include <string>

namespace gbrowser {
std::wstring Utf8ToWide(const std::string& text);
std::string WideToUtf8(const std::wstring& text);
// The serialized profile name limit is 64 UTF-16 units on every platform.
void ValidateProfileName(const std::wstring& name);
}
