#pragma once
#include "proxy_state.h"
#include "proxy_profile_model.h"
#include "include/cef_browser.h"
#include "include/cef_devtools_message_observer.h"
#include <functional>
#include <map>
namespace starryfish::mac {
// UI-thread only. All script calls are bound to a retained CDP Document object;
// navigation invalidates that object instead of granting a new document authority.
class ProxyController : public CefDevToolsMessageObserver {
 public:
  enum class Event { Changed, Applied, MenuReady, MenuUnavailable };
  ProxyController(CefRefPtr<CefBrowser> browser,std::shared_ptr<PrivateDirectory> profile,
                  std::string url,bool setup,std::function<void(Event)> changed);
  void DocumentReady();
  void Navigation();
  void Detach();
  bool Select(const std::string& name);
  bool ReadMenu();
  bool ready() const;
  bool started() const { return serial_!=0; }
  bool busy() const { return reloading_ || (operation_ && operation_->pending()); }
  bool verified() const { return operation_ && operation_->observing(); }
  bool menu_loading() const { return menu_loading_; }
  const std::optional<gbrowser::ProxyProfileMenu>& menu() const { return menu_; }
  const gbrowser::ProxyPreferenceState& preference() const { return preference_.state(); }
  void OnDevToolsAgentDetached(CefRefPtr<CefBrowser>) override { Navigation(); }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>,int,bool,const void*,size_t) override;
 private:
  enum class Kind { Bind, Script, Queue, Menu, Reply };
  struct Pending { Kind kind; uint64_t epoch,operation,menu,started; };
  void Tick();
  void Start(gbrowser::ProxyAction action,bool read_only,const std::string& name,bool explicit_selection);
  bool Call(Kind kind,const std::string& body);
  void Send(Kind kind,const std::string& method,CefRefPtr<CefDictionaryValue> parameters);
  void Query(const std::string& value);
  void Fail();
  void Notify(Event event);
  bool Has(Kind kind) const;
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<CefRegistration> registration_;
  std::shared_ptr<PrivateDirectory> profile_;
  ProxyPreference preference_;
  std::function<void(Event)> changed_;
  std::string url_,object_,frame_,custom_;
  std::unique_ptr<gbrowser::ProxyInitialization> operation_;
  std::optional<gbrowser::ProxyProfileMenu> menu_;
  std::map<int,Pending> pending_;
  uint64_t epoch_=0,serial_=0,menu_serial_=0,menu_started_=0;
  bool setup_,restore_started_=false,read_only_=false,explicit_=false,uncertain_before_=false,
       recorded_=false,reloading_=false,storage_failed_=false,menu_loading_=false,restore_pending_=false;
  IMPLEMENT_REFCOUNTING(ProxyController);
};
}
