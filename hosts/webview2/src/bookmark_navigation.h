#pragma once
#include "bookmark_navigation_model.h"

namespace gbrowser::webview {
inline bool IsBookmarkWindowName(std::wstring_view name) {
  return bookmark::IsWindowName<wchar_t>(name);
}
inline bool IsBookmarkNavigation(RunMode mode, const std::string& source, const std::string& target,
                                 bool gesture, bool main_frame) {
  return bookmark::IsNavigation(mode, source, target, gesture, main_frame);
}
}
