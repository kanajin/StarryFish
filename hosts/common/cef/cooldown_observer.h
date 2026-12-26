#pragma once
#ifdef __APPLE__
#include "skill_cooldown.h"
#else
#include "skill_cooldown_model.h"
#endif
#include "capture_host.h"
#include "include/cef_browser.h"
#include "include/cef_devtools_message_observer.h"
#include <functional>
#include <map>
#include <set>
namespace starryfish::cef {
using capture::CaptureSession;
using capture::CaptureBody;
using capture::CaptureFrameFields;
using capture::CaptureMetadata;
using capture::CaptureSources;
using capture::CaptureValue;
#ifdef __APPLE__
using mac::ParseCooldown;
#else
std::optional<gbrowser::cooldown::Snapshot> ParseCooldown(const std::string& body);
#endif
// One UI-thread Network owner, with independent CD and capture consumers.
class CooldownObserver : public CefDevToolsMessageObserver {
 public:
  using Predicate=std::function<bool(const std::string&)>;
  using Changed=std::function<void(const gbrowser::cooldown::Snapshot&)>;
  CooldownObserver(CefRefPtr<CefBrowser>,Predicate document,Predicate response,Changed,
      CaptureSession* capture=nullptr,size_t view=0,Predicate eligible={},bool listen=true);
  void Reset();
  void Listen(bool enabled);
  void Tick();
  void Detach();
  const gbrowser::cooldown::Snapshot& snapshot() const {return state_.snapshot();}
  size_t completions() const {return completions_;}
  size_t stale() const {return stale_;}
  size_t pending() const {return pending_.size();}
  size_t pending_bodies() const {return bodies_.size();}
  size_t requests() const {return sequence_;}
  bool ready() const {return ready_;}
  bool OnDevToolsMessage(CefRefPtr<CefBrowser>,const void*,size_t) override;
  void OnDevToolsAgentDetached(CefRefPtr<CefBrowser>) override;
  void OnDevToolsEvent(CefRefPtr<CefBrowser>,const CefString&,const void*,size_t) override;
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>,int,bool,const void*,size_t) override;
 private:
  struct Pending {
    uint64_t epoch=0,sequence=0;
    bool expected=false,skill=false;
    std::string mime,capture;
    double started=0;
    bool socket=false;
  };
  struct BodyTicket {Pending request;std::string id,capture;bool skill=false;};
  struct Target {std::string parent;bool ready=false;};
  enum class Control { Enable, Attach };
  using CommandKey=std::pair<std::string,int>;
  int Method(const std::string& target,const char*,CefRefPtr<CefDictionaryValue>);
  void Enable(const std::string& target);
  void Attach(const std::string& target);
  void RemoveTarget(const std::string& target);
  void Ready(const std::string& target);
  void Error(const std::string& target,const char* reason);
  void Result(const std::string& target,int,bool,CefRefPtr<CefDictionaryValue>);
  void Dispatch(const std::string& target,const std::string&,CefRefPtr<CefDictionaryValue>);
  bool Eligible() const;
  void Emit(const std::string& request,const std::string& kind,CefRefPtr<CefDictionaryValue> record);
  void Unavailable(const std::string& request,const char* reason);
  void Deliver(const Pending&,const gbrowser::cooldown::Snapshot&);
  void Event(const std::string& target,const std::string&,CefRefPtr<CefDictionaryValue>);
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<CefRegistration> registration_;
  Predicate document_,response_,eligible_;
  Changed changed_;
  CaptureSession* capture_;
  size_t view_;
  std::string capture_id_;
  gbrowser::cooldown::State state_;
  uint64_t sequence_=0;
  std::map<std::string,Pending> pending_;
  std::map<CommandKey,BodyTicket> bodies_;
  std::map<CommandKey,Control> controls_;
  std::map<std::string,Target> targets_;
  std::set<std::string> excluded_;
  size_t completions_=0,stale_=0;
  int child_command_=0;
  bool ready_=false,listening_=true,reconnect_=false;
  IMPLEMENT_REFCOUNTING(CooldownObserver);
};
}

#ifdef __APPLE__
namespace starryfish::mac { using cef::CooldownObserver; }
#endif
