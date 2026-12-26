#pragma once
#include "browser_policy.h"
#include "game_navigation.h"
#include "include/cef_browser.h"

namespace starryfish::cef {
inline void PageHistory(CefRefPtr<CefBrowser> browser, bool forward) {
  if (!browser || !browser->IsValid()) return;
  const auto frame = browser->GetMainFrame();
  if (!frame || !frame->IsMain() || !frame->IsValid()) return;
  const auto source = frame->GetURL().ToString();
  if (gbrowser::CopyableGameRoute<char>(source))
    frame->ExecuteJavaScript(std::string(gbrowser::GameHistorySource(forward)), source, 0);
  else if (forward) browser->GoForward();
  else browser->GoBack();
}
inline void ReloadPage(CefRefPtr<CefBrowser> browser, bool fresh) {
  if (!browser || !browser->IsValid()) return;
  if (fresh) browser->ReloadIgnoreCache();
  else browser->Reload();
}
inline void FindTextInPage(CefRefPtr<CefBrowser> browser, starryfish::browser::PageSearch& search,
                           std::string query, bool forward) {
  if (!browser || !browser->IsValid() || !search.Accept(browser->GetIdentifier(), query)) return;
  browser->GetHost()->Find(search.query(), forward, false, search.repeat());
}
}  // namespace starryfish::cef
