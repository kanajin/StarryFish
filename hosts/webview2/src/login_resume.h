#pragma once
#include "login_resume_model.h"

namespace gbrowser::webview {
using LoginResume = login::Resume<wchar_t>;
inline bool LoginResumeEntry(std::wstring_view url) {
  return login::ResumeEntry<wchar_t>(url);
}
}
