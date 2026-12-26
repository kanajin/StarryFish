#pragma once
#include "include/cef_request_context.h"

namespace starryfish::cef {
inline bool PrepareDownloadPrompt(CefRefPtr<CefRequestContext> context) {
  if (!context) return false;
  constexpr char key[] = "download.prompt_for_download";
  const auto prompts = [&] {
    auto value = context->GetPreference(key);
    return value && value->GetType() == VTYPE_BOOL && value->GetBool();
  };
  if (prompts()) return true;
  auto enabled = CefValue::Create();
  enabled->SetBool(true);
  CefString error;
  return context->CanSetPreference(key) && context->SetPreference(key, enabled, error) && prompts();
}
}  // namespace starryfish::cef
