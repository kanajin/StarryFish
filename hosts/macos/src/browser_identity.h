#pragma once
#include "include/cef_browser.h"
#include "include/cef_devtools_message_observer.h"
#include <functional>
#include <optional>
#include <string>
namespace starryfish::mac {
struct BrowserIdentity {
  std::string target,frame,opener,opener_frame;
};
// Read-only identity from the actual browser's inspector, never from page JS.
class BrowserIdentityQuery : public CefDevToolsMessageObserver {
 public:
  using Reply=std::function<void(std::optional<BrowserIdentity>)>;
  static CefRefPtr<BrowserIdentityQuery> Start(CefRefPtr<CefBrowser>,Reply);
  void Cancel();
  bool complete()const{return complete_;}
  void OnDevToolsAgentDetached(CefRefPtr<CefBrowser>) override;
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>,int,bool,const void*,size_t) override;
 private:
  BrowserIdentityQuery(CefRefPtr<CefBrowser>,Reply);
  void Begin();
  void Result(int,bool,const std::string&);
  void Finish(bool);
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<CefRegistration> registration_;
  Reply reply_;
  BrowserIdentity identity_;
  int target_pending_=0,frame_pending_=0;
  bool complete_=false;
  IMPLEMENT_REFCOUNTING(BrowserIdentityQuery);
};
}
