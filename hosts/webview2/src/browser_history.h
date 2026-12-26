#pragma once
#include "game_copy.h"

namespace gbrowser::webview {
inline const wchar_t* GameHistoryScript(const std::wstring& source, bool forward) {
  if (!CopyableGameUrl(source)) return nullptr;
  // The shared scripts contain only ASCII and no page-provided values.
  static const std::wstring back(GameHistorySource(false).begin(), GameHistorySource(false).end());
  static const std::wstring next(GameHistorySource(true).begin(), GameHistorySource(true).end());
  return forward ? next.c_str() : back.c_str();
}
}
