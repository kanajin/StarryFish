#pragma once
#include "include/cef_browser.h"
#include "include/cef_devtools_message_observer.h"
#include <functional>
#include <cstdint>
#include <string>
namespace starryfish::mac {
// One trusted operation at a time, bound to the exact retained Document.
// Timeout/navigation revokes the reply and never replays a submitted script.
class HelperDocument : public CefDevToolsMessageObserver {
 public:
  using Reply=std::function<void(bool,const std::string&)>;
  HelperDocument(CefRefPtr<CefBrowser> browser,std::string url);
  bool Call(std::string body,Reply reply);
  void Navigation();
  void Detach();
  bool busy() const {return bool(reply_);}
  void OnDevToolsAgentDetached(CefRefPtr<CefBrowser>) override {Finish(false);Navigation();}
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>,int,bool,const void*,size_t) override;
 private:
  bool Current() const;
  void Run();
  void Finish(bool success,const std::string& value={});
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<CefRegistration> registration_;
  std::string url_,origin_,frame_,object_,body_;
  Reply reply_;
  int pending_=0;
  uint64_t epoch_=0;
  bool binding_=false;
  IMPLEMENT_REFCOUNTING(HelperDocument);
};
}
