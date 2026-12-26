#pragma once
#include "game_navigation.h"
#include <string>

namespace gbrowser::webview {
using gbrowser::GameCopy;
inline bool CopyableGameUrl(const std::wstring& url) {
  return CopyableGameRoute<wchar_t>(url);
}
inline GameCopy PlanGameCopy(const std::wstring& primary, const std::wstring& secondary) {
  return gbrowser::PlanGameCopy<wchar_t>(primary, secondary);
}
}
