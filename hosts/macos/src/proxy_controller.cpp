#include "proxy_controller.h"
#include "embedded_scripts.h"
#include "include/cef_parser.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#ifdef STARRYFISH_SHELL_SMOKE
#include <iostream>
#endif
namespace starryfish::mac {
using namespace gbrowser;
namespace {
uint64_t Now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
std::string Quote(const std::string& text) { auto v=CefValue::Create();v->SetString(text);return CefWriteJSON(v,JSON_WRITER_DEFAULT).ToString(); }
CefRefPtr<CefDictionaryValue> Object(const void* data,size_t size) {
  if(!data || size>80000) return nullptr;
  auto value=CefParseJSON(CefString(static_cast<const char*>(data),size),JSON_PARSER_RFC);
  return value && value->GetType()==VTYPE_DICTIONARY?value->GetDictionary():nullptr;
}
}
ProxyController::ProxyController(CefRefPtr<CefBrowser> browser,std::shared_ptr<PrivateDirectory> profile,
    std::string url,bool setup,std::function<void(Event)> changed)
    :browser_(browser),profile_(std::move(profile)),preference_(profile_),changed_(std::move(changed)),url_(std::move(url)),setup_(setup) {
  CEF_REQUIRE_UI_THREAD();
  registration_=browser_->GetHost()->AddDevToolsMessageObserver(this);
  Tick();
}
bool ProxyController::ready() const {
  if(!browser_ || object_.empty() || storage_failed_ || reloading_) return false;
  const auto frame=browser_->GetMainFrame();
  if(!frame || frame->GetIdentifier()!=frame_) return false;
  const auto url=frame->GetURL().ToString();
  return url.substr(0,url.find('#'))==url_;
}
void ProxyController::Notify(Event event) { if(changed_) changed_(event); }
void ProxyController::Navigation() {
  CEF_REQUIRE_UI_THREAD();
  ++epoch_;object_.clear();frame_.clear();pending_.clear();menu_.reset();restore_pending_=false;
  const bool had_menu=menu_loading_;menu_loading_=false;
  Fail();if(had_menu) Notify(Event::MenuUnavailable);
}
void ProxyController::Detach() { changed_={};Navigation();registration_=nullptr;browser_=nullptr; }
void ProxyController::Fail() {
  if(operation_) { operation_->Invalidate(1);operation_->RevokeObservation(); }
  restore_pending_=false;reloading_=false;Notify(Event::Changed);
}
bool ProxyController::Has(Kind kind) const {
  return std::any_of(pending_.begin(),pending_.end(),[&](const auto& entry){return entry.second.kind==kind;});
}
void ProxyController::Send(Kind kind,const std::string& method,CefRefPtr<CefDictionaryValue> parameters) {
  if(!browser_ || pending_.size()>=4) throw std::runtime_error("controller unavailable");
  const auto command=browser_->GetHost()->ExecuteDevToolsMethod(0,method,parameters);
  if(!command) throw std::runtime_error("controller unavailable");
  pending_.emplace(command,Pending{kind,epoch_,serial_,menu_serial_,Now()});
}
bool ProxyController::Call(Kind kind,const std::string& body) {
  if(!ready()) return false;
  auto parameters=CefDictionaryValue::Create();parameters->SetString("objectId",object_);
  parameters->SetString("functionDeclaration","function(){if(this!==document || location.href.split('#')[0]!=="+Quote(url_)+
      " || !globalThis.chrome || !chrome.runtime || 'chrome-extension://'+chrome.runtime.id+'/options.html'!=="+Quote(url_)+
      ") throw new Error('controller changed');"+body+"}");
  parameters->SetBool("returnByValue",true);parameters->SetBool("awaitPromise",false);
  Send(kind,"Runtime.callFunctionOn",parameters);return true;
}
void ProxyController::DocumentReady() {
  CEF_REQUIRE_UI_THREAD();
  if(!browser_ || ready() || Has(Kind::Bind)) return;
  const auto frame=browser_->GetMainFrame();if(!frame) return;
  const auto url=frame->GetURL().ToString();if(url.substr(0,url.find('#'))!=url_) return;
  frame_=frame->GetIdentifier();
  auto parameters=CefDictionaryValue::Create();parameters->SetString("expression","(()=>{if(location.href.split('#')[0]!=="+Quote(url_)+
      " || !globalThis.chrome || !chrome.runtime || 'chrome-extension://'+chrome.runtime.id+'/options.html'!=="+Quote(url_)+
      ") return null;return document;})()");
  parameters->SetBool("returnByValue",false);
  try {Send(Kind::Bind,"Runtime.evaluate",parameters);}catch(...){Fail();}
}
bool ProxyController::ReadMenu() {
  if(!ready() || menu_loading_) return false;
  menu_loading_=true;menu_.reset();menu_started_=Now();++menu_serial_;
  try {
    if(Call(Kind::Script,std::string(kProxyProfilesScript)+"("+Quote(url_)+");"+kProxyMenuScript+"("+std::to_string(menu_serial_)+","+Quote(url_)+");")) return true;
  } catch(...) {}
  menu_loading_=false;return false;
}
bool ProxyController::Select(const std::string& name) {
  if(!ready() || busy() || !ValidProxyProfileName(name)) return false;
  try {Start(ProxyAction::Custom,false,name,true);return true;}catch(...){Fail();return false;}
}
void ProxyController::Start(ProxyAction action,bool read_only,const std::string& name,bool explicit_selection) {
  if(!ready() || busy() || (!read_only && preference_.state().uncertain && !explicit_selection)) throw StorageFailure();
  read_only_=read_only;explicit_=explicit_selection;uncertain_before_=preference_.state().uncertain;
  custom_=name;recorded_=false;restore_pending_=false;
  operation_=std::make_unique<ProxyInitialization>(++serial_,1,browser_->GetIdentifier(),frame_,profile_->path().filename().string(),Now(),action);
  const auto serial=std::to_string(serial_), url=Quote(url_);
  const auto script=std::string(kProxyProfilesScript)+"("+url+");"+kProxyBridge+"("+serial+","+url+");"+
    kProxyScript+"("+serial+","+url+","+kInitialProxyOptions+","+Quote(std::string(ProxyActionName(action)))+","+
    (read_only?"true":"false")+","+Quote(ProxyProfileHex(custom_))+","+(!read_only && action!=ProxyAction::Initialize?"true":"false")+");";
  if(!Call(Kind::Script,script)) throw std::runtime_error("controller unavailable");
  Notify(Event::Changed);
}
void ProxyController::Query(const std::string& value) {
  const auto split=value.find('|');uint32_t sequence=0;
  if(value.size()>64 || split==value.npos || !split || split>10 || value.front()=='0' ||
      value.find_first_not_of("0123456789:abcdefghijklmnopqrstuvwxyz",split+1)!=value.npos) throw std::runtime_error("invalid queue");
  const auto number=std::from_chars(value.data(),value.data()+split,sequence);
  if(!sequence || number.ec!=std::errc{} || number.ptr!=value.data()+split) throw std::runtime_error("invalid queue");
  const auto result=operation_->Query(value.substr(split+1),1,browser_->GetIdentifier(),frame_,profile_->path().filename().string(),Now());
  const auto state=operation_->state();
  try {
    if(result==ProxyInitializationReply::Authorize && state==ProxyInitializationState::Running && !read_only_ && operation_->action()!=ProxyAction::Initialize)
      preference_.BeginWrite(explicit_);
    if(result!=ProxyInitializationReply::Reject && state==ProxyInitializationState::ValuesMatched && !recorded_ && operation_->action()!=ProxyAction::Initialize)
      preference_.Matched(operation_->action(),custom_);
    if(!read_only_ && !uncertain_before_ && (state==ProxyInitializationState::PreflightDifferent || state==ProxyInitializationState::PreflightUnavailable)) preference_.NoWrite();
  } catch(...) { storage_failed_=true;throw; }
  const char* answer=result==ProxyInitializationReply::Reject?"denied":result==ProxyInitializationReply::Authorize?"authorized":"received";
  if(!Call(Kind::Reply,"if(window.__gbrowserProxyActionOperation==="+std::to_string(serial_)+
      ") window.__gbrowserProxyReply("+std::to_string(sequence)+","+Quote(answer)+");")) throw std::runtime_error("reply unavailable");
  if(result!=ProxyInitializationReply::Reject && state==ProxyInitializationState::ValuesMatched && !recorded_) {
    recorded_=true;
    if(operation_->action()==ProxyAction::Initialize) reloading_=true;
    if(!read_only_ && operation_->action()!=ProxyAction::Initialize) Notify(Event::Applied);
  }
  if(read_only_ && !uncertain_before_ && state==ProxyInitializationState::PreflightDifferent) restore_pending_=true;
  Notify(Event::Changed);
}
void ProxyController::Tick() {
  if(!browser_) return;
  try {
    for(auto it=pending_.begin();it!=pending_.end();) {
      if(Now()-it->second.started<5000) {++it;continue;}
      const auto kind=it->second.kind;it=pending_.erase(it);
      if(kind==Kind::Menu) {menu_loading_=false;Notify(Event::MenuUnavailable);} else Fail();
    }
    if(menu_loading_ && Now()-menu_started_>=60000) {menu_loading_=false;Notify(Event::MenuUnavailable);}
    if(operation_ && operation_->Expire(Now())) {
      if(!read_only_ && !uncertain_before_ && operation_->state()==ProxyInitializationState::PreflightUnavailable) {
        try {preference_.NoWrite();}catch(...){storage_failed_=true;throw;}
      }
      Notify(Event::Changed);
    }
    if(ready() && restore_pending_ && pending_.empty()) {const auto saved=preference_.state();restore_pending_=false;Start(*saved.choice,false,saved.custom_name,false);}
    if(ready() && operation_ && (operation_->pending() || operation_->observing()) && !Has(Kind::Queue) && !Has(Kind::Reply) && !Has(Kind::Script))
      Call(Kind::Queue,"return window.__gbrowserProxyTake ? window.__gbrowserProxyTake() : null;");
    if(ready() && menu_loading_ && !Has(Kind::Menu) && !Has(Kind::Script))
      Call(Kind::Menu,"return window.__starryfishProxyMenuTake ? window.__starryfishProxyMenuTake("+std::to_string(menu_serial_)+") : null;");
  } catch(...) {Fail();}
  CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<ProxyController> self){self->Tick();},CefRefPtr<ProxyController>(this)),200);
}
void ProxyController::OnDevToolsMethodResult(CefRefPtr<CefBrowser>,int id,bool success,const void* data,size_t size) {
  const auto found=pending_.find(id);if(found==pending_.end()) return;
  const auto request=found->second;pending_.erase(found);
  if(request.epoch!=epoch_ || (request.kind!=Kind::Menu && request.operation!=serial_) || (request.kind==Kind::Menu && request.menu!=menu_serial_)) return;
  try {
    auto args=Object(data,size);
    if(!success || !args || args->HasKey("exceptionDetails")) throw std::runtime_error("script unavailable");
    const auto result=args->GetDictionary("result");if(!result) throw std::runtime_error("invalid result");
    if(request.kind==Kind::Bind) {
      object_=result->GetString("objectId").ToString();reloading_=false;
      if(object_.empty() || object_.size()>1024 || !ready()) throw std::runtime_error("document unavailable");
      if(setup_) {
        setup_=false;
        try {BeginProxySetup(profile_);} catch(...) {storage_failed_=true;throw;}
        Start(ProxyAction::Initialize,false,{},false);
      } else if(!restore_started_) {
        restore_started_=true;
        try {Call(Kind::Script,std::string("void ")+kProxyIntervalMigration+"("+Quote(url_)+");");} catch(...) {}
        const auto saved=preference_.state();if(saved.choice) Start(*saved.choice,true,saved.custom_name,false);
      }
      Notify(Event::Changed);return;
    }
    // A successful acknowledgement may itself cause the original options page
    // to reload. It grants no additional authority on its return to the host.
    if(request.kind==Kind::Reply || request.kind==Kind::Script) return;
    if(!ready()) throw std::runtime_error("document changed");
    if(request.kind==Kind::Queue || request.kind==Kind::Menu) {
      if(result->GetString("subtype")=="null") return;
      if(result->GetString("type")!="string" || result->GetType("value")!=VTYPE_STRING) throw std::runtime_error("invalid result");
      const auto value=result->GetString("value").ToString();
      if(request.kind==Kind::Queue) Query(value);
      else {menu_=DecodeProxyProfileMenu(value);menu_loading_=false;Notify(Event::MenuReady);}
    }
  } catch(...) {
#ifdef STARRYFISH_SHELL_SMOKE
    std::cout<<"SHELL diagnostic_proxy="<<static_cast<int>(request.kind)<<","<<success<<","<<(operation_?static_cast<int>(operation_->state()):-1)<<std::endl;
#endif
    if(request.kind==Kind::Menu) {menu_loading_=false;menu_.reset();Notify(Event::MenuUnavailable);}
    else { if(request.kind==Kind::Bind) object_.clear();Fail(); }
  }
}
}
