#pragma once
#include "include/cef_browser.h"
#include "include/cef_devtools_message_observer.h"
#include <functional>
namespace starryfish::mac {
// UI-thread observer of bounded public geometry, with no page-to-native bridge.
class GameUi : public CefDevToolsMessageObserver {
 public:
  struct Geometry {int moba=0,menu=0,width=0;};
  GameUi(CefRefPtr<CefBrowser> browser,std::function<void(Geometry)> changed);
  void Poll();
  void Reset();
  void Detach();
  void OnDevToolsAgentDetached(CefRefPtr<CefBrowser>) override {Reset();}
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>,int,bool,const void*,size_t) override;
 private:
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<CefRegistration> registration_;
  std::function<void(Geometry)> changed_;
  std::string url_,frame_;
  uint64_t sent_=0;
  int pending_=0;
  bool stalled_=false;
  IMPLEMENT_REFCOUNTING(GameUi);
};
}
