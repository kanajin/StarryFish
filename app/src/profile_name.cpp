#include "profile_text.h"
#include <cstdint>
#include <stdexcept>

namespace gbrowser {
void ValidateProfileName(const std::wstring& name) {
  bool visible = false;
  size_t units = 0;
  const auto invalid = [] {
    throw std::runtime_error("资料名称不能为空、全为半角空格或包含控制字符；最多64个UTF-16单位（部分字符占2个单位）。请检查输入；若来自既有文件，请保留文件并停止操作。");
  };
  if (name.empty() || name.size() > 64) invalid();
  for (size_t i = 0; i < name.size(); ++i) {
    auto c = static_cast<uint32_t>(name[i]);
    if constexpr (sizeof(wchar_t) == 2) {
      if (c >= 0xd800 && c <= 0xdbff) {
        if (++i >= name.size()) invalid();
        const auto low = static_cast<uint32_t>(name[i]);
        if (low < 0xdc00 || low > 0xdfff) invalid();
        c = 0x10000 + ((c - 0xd800) << 10) + low - 0xdc00;
      }
    }
    if (c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff) || c < 32 || (c >= 0x7f && c <= 0x9f)) invalid();
    visible |= c != ' ';
    units += c > 0xffff ? 2 : 1;
    if (units > 64) invalid();
  }
  if (!visible) invalid();
}
}
