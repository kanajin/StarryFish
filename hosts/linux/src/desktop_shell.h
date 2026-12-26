#pragma once
#include "include/cef_client.h"
#include "include/cef_browser.h"
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace starryfish::linux_host {
class CacheRouter;
class DesktopShell : public virtual CefBaseRefCounted {
 public:
  virtual void BrowserFocused(CefRefPtr<CefBrowser> browser) = 0;
  virtual bool GameKey(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event) = 0;
  virtual bool Popup(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int popup,
                     const std::string& target, const std::string& name, bool gesture, CefRefPtr<CefClient>& client) = 0;
  virtual void PopupAborted(int opener, int popup) = 0;
  virtual void Download(CefRefPtr<CefDownloadItem> item, CefRefPtr<CefDownloadItemCallback> callback) = 0;
  virtual void BrowserCreated(CefRefPtr<CefBrowser> browser) = 0;
  virtual bool BrowserReadyToClose(CefRefPtr<CefBrowser> browser) = 0;
  virtual void BrowserClosed(CefRefPtr<CefBrowser> browser) = 0;
  virtual void TitleChanged(CefRefPtr<CefBrowser> browser, const CefString& title) = 0;
  virtual void AddressChanged(CefRefPtr<CefBrowser> browser, const CefString& url) = 0;
  virtual void NavigationStarted(CefRefPtr<CefBrowser> browser) = 0;
  virtual void MainResponse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int status) = 0;
  virtual void NavigationFinished(CefRefPtr<CefBrowser> browser) = 0;
  virtual void FaviconChanged(CefRefPtr<CefBrowser> browser,
                              const std::vector<CefString>& urls) = 0;
  virtual bool AllowNavigation(CefRefPtr<CefBrowser> browser, const std::string& url) = 0;
  virtual void DialogClosed() = 0;
};
CefRefPtr<DesktopShell> CreateDesktopShell(CefRefPtr<CefClient> client,
                                         const std::string& initial_url,
                                         const std::filesystem::path& config,
                                         const std::filesystem::path& cache,
                                         std::shared_ptr<CacheRouter> router);
}  // namespace starryfish::linux_host
