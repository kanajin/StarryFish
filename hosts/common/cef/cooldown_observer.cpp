#include "cooldown_observer.h"
#include "gbf_policy.h"
#include <limits>
#include <vector>
#include "include/cef_parser.h"
#include "include/wrapper/cef_helpers.h"
namespace starryfish::cef {
namespace {
using Dict=CefRefPtr<CefDictionaryValue>;
Dict Object(const void* data,size_t size) {
  if(!data || size>2*1024*1024) return nullptr;
  auto value=CefParseJSON(CefString(static_cast<const char*>(data),size),JSON_PARSER_RFC);
  return value && value->GetType()==VTYPE_DICTIONARY?value->GetDictionary():nullptr;
}
Dict Object(const std::string& data) {
  if(data.size()>4*1024*1024) return nullptr;
  auto value=CefParseJSON(data,JSON_PARSER_RFC);
  return value && value->GetType()==VTYPE_DICTIONARY?value->GetDictionary():nullptr;
}
std::string Encode(Dict object) {auto value=CefValue::Create();value->SetDictionary(object);return CefWriteJSON(value,JSON_WRITER_DEFAULT);}
Dict Child(Dict object,const char* name) {auto child=object->GetDictionary(name);return child?child:CefDictionaryValue::Create();}
Dict Metadata(Dict object) {return Object(CaptureMetadata(Encode(object)));}
std::string Text(Dict object,const char* key) {return object->GetString(key).ToString();}
double Number(Dict object,const char* key,double fallback=0) {
  return object->GetType(key)==VTYPE_DOUBLE?object->GetDouble(key):object->GetType(key)==VTYPE_INT?object->GetInt(key):fallback;
}
bool Game(const std::string& url) {return gbrowser::IsGbfPageUrl(url) && !gbrowser::IsGbfLoginUrl(url);}
}
CooldownObserver::CooldownObserver(CefRefPtr<CefBrowser> browser,Predicate document,Predicate response,Changed changed,
    CaptureSession* capture,size_t view,Predicate eligible,bool listen)
    :browser_(browser),document_(std::move(document)),response_(std::move(response)),eligible_(std::move(eligible)),
      changed_(std::move(changed)),capture_(capture),view_(view),listening_(listen) {
  CEF_REQUIRE_UI_THREAD();
  registration_=browser_->GetHost()->AddDevToolsMessageObserver(this);
  Enable("");Tick();
}
int CooldownObserver::Method(const std::string& target,const char* name,Dict params) {
  if(!browser_ || !browser_->IsValid()) return 0;
  if(target.empty()) return browser_->GetHost()->ExecuteDevToolsMethod(0,name,params);
  if(!targets_.count(target) || child_command_==std::numeric_limits<int>::min()) return 0;
  // Raw sends do not reserve CEF's positive IDs. Negative IDs keep the namespaces disjoint.
  const auto id=--child_command_;auto message=CefDictionaryValue::Create();
  message->SetInt("id",id);message->SetString("sessionId",target);message->SetString("method",name);
  if(params) message->SetDictionary("params",params);
  const auto encoded=Encode(message);
  return browser_->GetHost()->SendDevToolsMessage(encoded.data(),encoded.size())?id:0;
}
void CooldownObserver::Error(const std::string& target,const char* reason) {
  auto record=CefDictionaryValue::Create();record->SetString("reason",reason);record->SetString("target_session",target);Emit("","observer_error",record);
}
void CooldownObserver::Ready(const std::string& target) {
  auto record=CefDictionaryValue::Create();record->SetString("state","ready");record->SetString("target_session",target);Emit("","observer_ready",record);
}
void CooldownObserver::Enable(const std::string& target) {
  auto limits=CefDictionaryValue::Create();limits->SetInt("maxTotalBufferSize",2*1024*1024);
  limits->SetInt("maxResourceBufferSize",1024*1024);limits->SetInt("maxPostDataSize",1024*1024);
  const auto id=Method(target,"Network.enable",limits);
  if(id) controls_.emplace(CommandKey{target,id},Control::Enable);else Error(target,"Network.enable_failed");
}
void CooldownObserver::Attach(const std::string& target) {
  auto args=CefDictionaryValue::Create();args->SetBool("autoAttach",true);args->SetBool("waitForDebuggerOnStart",false);args->SetBool("flatten",true);
  auto filters=CefListValue::Create();
  for(const auto* type:{"iframe","worker"}) {auto filter=CefDictionaryValue::Create();filter->SetString("type",type);filter->SetBool("exclude",false);filters->SetDictionary(filters->GetSize(),filter);}
  auto exclude=CefDictionaryValue::Create();exclude->SetBool("exclude",true);filters->SetDictionary(filters->GetSize(),exclude);args->SetList("filter",filters);
  const auto id=Method(target,"Target.setAutoAttach",args);
  if(id) controls_.emplace(CommandKey{target,id},Control::Attach);else Error(target,"child_target_auto_attach_unavailable");
}
void CooldownObserver::RemoveTarget(const std::string& target) {
  if(target.empty() || !targets_.count(target)) return;
  std::vector<std::string> children;
  for(const auto& [id,state]:targets_) if(state.parent==target) children.push_back(id);
  for(const auto& id:children) RemoveTarget(id);
  const auto prefix=target+":";
  for(auto it=pending_.begin();it!=pending_.end();) {
    if(it->first.rfind(prefix,0)!=0) {++it;continue;}
    if(it->second.capture==capture_id_) {
      auto record=CefDictionaryValue::Create();record->SetString("terminal","detached");record->SetString("reason","target_detached");record->SetBool("body_unavailable",true);
      Emit(it->first,it->second.socket?"websocket_end":"request_end",record);
    }
    it=pending_.erase(it);
  }
  for(auto it=excluded_.begin();it!=excluded_.end();) {if(it->rfind(prefix,0)==0) it=excluded_.erase(it);else ++it;}
  for(auto it=bodies_.begin();it!=bodies_.end();) {
    if(it->first.first!=target) {++it;continue;}
    if(it->second.capture==capture_id_) Unavailable(it->second.id,"target_detached");
    it=bodies_.erase(it);
  }
  for(auto it=controls_.begin();it!=controls_.end();) {if(it->first.first==target) it=controls_.erase(it);else ++it;}
  targets_.erase(target);
  auto record=CefDictionaryValue::Create();record->SetString("target_session",target);record->SetString("reason","target_detached");Emit("","observer_detached",record);
}
bool CooldownObserver::Eligible() const {
  return browser_ && browser_->IsValid() && browser_->GetMainFrame() &&
      (eligible_?eligible_(browser_->GetMainFrame()->GetURL()):document_(browser_->GetMainFrame()->GetURL()));
}
void CooldownObserver::Emit(const std::string& request,const std::string& kind,Dict record) {
  if(!capture_ || capture_id_.empty() || !Eligible() || capture_->Active()!=capture_id_) return;
  if(!record) {capture_->Loss(capture_id_);return;}
  if(!request.empty()) {
    const auto delimiter=request.find(':');
    record->SetString("target_session",request.substr(0,delimiter));record->SetString("cdp_request_id",request.substr(delimiter+1));
  }
  capture_->Add(capture_id_,view_,request,kind,Encode(record));
}
void CooldownObserver::Tick() {
  CEF_REQUIRE_UI_THREAD();
  const auto next=capture_ && Eligible()?capture_->Active():std::string{};
  // Agent detachment cancels subscriptions and pending method replies in CEF.
  // Retry once on the next host tick; a failed enable remains an explicit error.
  if(reconnect_ && Eligible() && (listening_ || !next.empty())) {reconnect_=false;Enable("");}
  if(next==capture_id_) return;
  capture_id_=next;
  if(ready_ && !next.empty()) {
    Ready("");
    for(const auto& [target,state]:targets_) if(state.ready) Ready(target);
  }
}
void CooldownObserver::Reset() {
  CEF_REQUIRE_UI_THREAD();
  state_.Reset();pending_.clear();bodies_.clear();excluded_.clear();
  if(!capture_id_.empty()) {auto record=CefDictionaryValue::Create();record->SetString("reason","document_changed");Emit("","observer_reset",record);}
  if(changed_) changed_(state_.snapshot());
}
void CooldownObserver::Listen(bool enabled) {
  CEF_REQUIRE_UI_THREAD();
  if(listening_==enabled) return;
  listening_=enabled;state_.Reset();if(changed_) changed_(state_.snapshot());
}
void CooldownObserver::Detach() {
  CEF_REQUIRE_UI_THREAD();
  if(browser_ && browser_->IsValid()) {
    auto args=CefDictionaryValue::Create();args->SetBool("autoAttach",false);args->SetBool("waitForDebuggerOnStart",false);args->SetBool("flatten",true);
    Method("","Target.setAutoAttach",args);Method("","Network.disable",nullptr);
  }
  Reset();controls_.clear();targets_.clear();changed_={};ready_=false;reconnect_=false;registration_=nullptr;browser_=nullptr;capture_=nullptr;capture_id_.clear();
}
void CooldownObserver::OnDevToolsAgentDetached(CefRefPtr<CefBrowser>) {
  CEF_REQUIRE_UI_THREAD();
  ready_=false;controls_.clear();targets_.clear();Reset();Error("","devtools_agent_detached");reconnect_=true;
}
void CooldownObserver::Deliver(const Pending& pending,const gbrowser::cooldown::Snapshot& snapshot) {
  if(!listening_ || !Eligible() || !ready_ || !document_(browser_->GetMainFrame()->GetURL())) return;
  if(!state_.Apply(pending.epoch,pending.sequence,snapshot)) {++stale_;return;}
  if(changed_) changed_(state_.snapshot());
}
void CooldownObserver::Unavailable(const std::string& request,const char* reason) {
  auto record=CefDictionaryValue::Create();record->SetBool("body_unavailable",true);record->SetString("reason",reason);Emit(request,"response_body",record);
}
bool CooldownObserver::OnDevToolsMessage(CefRefPtr<CefBrowser>,const void* data,size_t size) {
  CEF_REQUIRE_UI_THREAD();
  // CEF's convenience parser does not route flattened child-session messages.
  if(size>2*1024*1024) {if(capture_) capture_->Loss(capture_id_);Reset();return true;}
  auto message=Object(data,size);
  if(!message || !message->HasKey("sessionId")) return false;
  const auto target=Text(message,"sessionId");
  if(target.empty() || !targets_.count(target)) return true;
  try {
    if(message->GetType("id")==VTYPE_INT) Result(target,message->GetInt("id"),message->HasKey("result"),message->GetDictionary("result"));
    else Dispatch(target,Text(message,"method"),Child(message,"params"));
  } catch(...) {if(capture_) capture_->Loss(capture_id_);Reset();}
  return true;
}
void CooldownObserver::OnDevToolsEvent(CefRefPtr<CefBrowser>,const CefString& method,const void* data,size_t size) {
  CEF_REQUIRE_UI_THREAD();
  try {
    const auto args=Object(data,size);
    if(args) Dispatch("",method.ToString(),args);else {if(capture_) capture_->Loss(capture_id_);if(listening_) Reset();}
  } catch(...) {if(capture_) capture_->Loss(capture_id_);if(listening_) Reset();}
}
void CooldownObserver::Dispatch(const std::string& target,const std::string& event,Dict args) {
  if(!browser_) return;
  if(event=="Target.detachedFromTarget") {RemoveTarget(Text(args,"sessionId"));return;}
  if(event=="Target.attachedToTarget") {
    const auto attached=Text(args,"sessionId");const auto info=Child(args,"targetInfo");const auto type=Text(info,"type");
    if(attached.empty() || attached.size()>256 || targets_.count(attached)) return;
    if(!Eligible() || !gbrowser::capture::CapturableChildTarget(type,Text(info,"url")) || targets_.size()>=32) {
      auto params=CefDictionaryValue::Create();params->SetString("sessionId",attached);Method(target,"Target.detachFromTarget",params);
      if(targets_.size()>=32) Error(target,"child_target_capacity");
      return;
    }
    targets_.emplace(attached,Target{target,false});Enable(attached);return;
  }
  if(!ready_ || !Eligible() || (!target.empty() && (!targets_.count(target) || !targets_.at(target).ready))) return;
  Tick();if(!listening_ && capture_id_.empty()) return;
  const bool socket=event.rfind("Network.webSocket",0)==0;
  if(socket && capture_id_.empty()) return;
  if(event!="Network.requestWillBeSent" && event!="Network.responseReceived" && event!="Network.loadingFinished" && event!="Network.loadingFailed" &&
      event!="Network.webSocketCreated" && event!="Network.webSocketWillSendHandshakeRequest" && event!="Network.webSocketHandshakeResponseReceived" &&
      event!="Network.webSocketFrameSent" && event!="Network.webSocketFrameReceived" && event!="Network.webSocketClosed" && event!="Network.webSocketFrameError") return;
  Event(target,event,args);
}
void CooldownObserver::Event(const std::string& target,const std::string& event,Dict args) {
  const auto raw_id=Text(args,"requestId");if(raw_id.empty() || raw_id.size()>256) return;
  const auto id=target+":"+raw_id;
  const bool socket=event.rfind("Network.webSocket",0)==0;
  if(event=="Network.requestWillBeSent" || event=="Network.webSocketCreated") {
    auto request=socket?args:Child(args,"request");const auto url=Text(request,"url"),document=Text(args,"documentURL");
    const bool game=Game(document);
    auto initiator=Child(args,"initiator");const auto sources=CaptureSources(Encode(initiator));
    if(excluded_.count(id) || gbrowser::capture::ExcludeSource(document,url,game,sources)) {
      if(excluded_.size()>=4096) {
        auto record=CefDictionaryValue::Create();record->SetString("reason","source_filter_capacity");Emit("","observer_error",record);
        if(capture_) capture_->Stop();
        Reset();
      }
      else if(excluded_.insert(id).second && capture_) capture_->Filtered(capture_id_);
      pending_.erase(id);return;
    }
    const bool skill=listening_ && !socket && document_(document) && response_(url);
    if(capture_id_.empty() && !skill) {pending_.erase(id);return;}
    if(pending_.size()>=4096 && !pending_.count(id)) {if(capture_) capture_->Loss(capture_id_);if(skill) Reset();return;}
    if(args->HasKey("redirectResponse")) {
      auto redirect=Metadata(Child(args,"redirectResponse"));redirect->SetString("terminal","redirect");
      redirect->SetBool("body_unavailable",true);redirect->SetString("reason","redirect_body_not_exposed");Emit(id,"response",redirect);
    }
    const bool expected=url.find("/start.json")!=url.npos || url.find("/ability_result.json")!=url.npos || url.find("/normal_attack_result.json")!=url.npos;
    pending_.insert_or_assign(id,Pending{state_.epoch(),skill?++sequence_:0,expected,skill,"",capture_id_,Number(args,"timestamp"),socket});
    if(capture_id_.empty()) return;
    auto record=Metadata(request);record->SetDictionary("context",Metadata(args));
    record->SetString("source_attribution",sources.incomplete?"incomplete_initiator":sources.extension && !sources.page && game?
        "game_document_extension_initiator":sources.extension?"mixed_page_extension":"game_view");
    record->SetString("initiator_type",Text(initiator,"type"));bool redacted=false;
    record->SetDictionary("initiator",Object(CaptureValue(Encode(initiator),redacted)));if(redacted) record->SetBool("redacted",true);
    record->SetString("terminal","pending");
    if(request->HasKey("postData")) {
      auto headers=Child(request,"headers");CefDictionaryValue::KeyList keys;headers->GetKeys(keys);std::string mime;
      for(const auto& key:keys) if(gbrowser::capture::Lower(key)=="content-type") mime=headers->GetString(key);
      record->SetDictionary("body",Object(CaptureBody(Text(request,"postData"),mime)));
    } else if(request->GetBool("hasPostData")) {
      auto body=CefDictionaryValue::Create();body->SetBool("body_unavailable",true);body->SetString("reason","request_body_not_exposed_or_multipart");record->SetDictionary("body",body);
    }
    Emit(id,socket?"websocket_created":"request",record);return;
  }
  if(excluded_.count(id)) {if(event=="Network.loadingFinished" || event=="Network.loadingFailed" || event=="Network.webSocketClosed" || event=="Network.webSocketFrameError") excluded_.erase(id);return;}
  auto found=pending_.find(id);
  if(found==pending_.end()) {
    if(capture_id_.empty()) return;
    if(pending_.size()>=4096) {capture_->Loss(capture_id_);return;}
    found=pending_.emplace(id,Pending{}).first;found->second.started=Number(args,"timestamp");found->second.socket=socket;
  }
  if(!capture_id_.empty() && found->second.capture!=capture_id_) {
    found->second.capture=capture_id_;auto record=CefDictionaryValue::Create();record->SetBool("request_context_unavailable",true);
    record->SetString("reason","request_started_before_observation_or_prior_event_missing");record->SetString("terminal","pending");Emit(id,socket?"websocket_created":"request",record);
  }
  if(socket) {
    if(event=="Network.webSocketWillSendHandshakeRequest" || event=="Network.webSocketHandshakeResponseReceived") {
      const bool request=event=="Network.webSocketWillSendHandshakeRequest";
      Emit(id,request?"websocket_handshake_request":"websocket_handshake_response",Metadata(Child(args,request?"request":"response")));
    } else if(event=="Network.webSocketFrameSent" || event=="Network.webSocketFrameReceived") {
      const auto frame=Child(args,"response");const auto opcode=Number(frame,"opcode");const auto payload=Text(frame,"payloadData");
      auto record=Object(CaptureBody(payload,"websocket",opcode!=1));
      record->SetDictionary("gbf_cd_extraction",Object(CaptureFrameFields(payload,opcode==1)));
      record->SetDouble("opcode",opcode);record->SetDouble("timestamp",Number(args,"timestamp"));
      record->SetString("direction",event=="Network.webSocketFrameSent"?"sent":"received");Emit(id,"websocket_frame",record);
    } else {
      auto record=Metadata(args);record->SetString("terminal",event=="Network.webSocketClosed"?"closed":"failed");
      if(event=="Network.webSocketFrameError") record->SetString("error","runtime_websocket_error");
      Emit(id,"websocket_end",record);pending_.erase(found);
    }
    return;
  }
  if(event=="Network.responseReceived") {
    auto response=Child(args,"response");found->second.mime=Text(response,"mimeType").substr(0,256);
    auto record=Metadata(response);record->SetDouble("elapsed_ms",(Number(args,"timestamp",found->second.started)-found->second.started)*1000);
    Emit(id,"response",record);return;
  }
  const auto request=found->second;pending_.erase(found);
  auto record=Metadata(args);
  if(event=="Network.loadingFailed") {
    record->SetString("terminal",args->GetBool("canceled")?"canceled":"failed");
    auto error=Text(args,"errorText");
    if(error.size()>80 || error.rfind("net::ERR_",0)!=0 || error.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_:")!=error.npos) error="runtime_request_failed";
    record->SetString("error",error);record->SetBool("body_unavailable",true);record->SetString("reason","request_failed");
    if(request.skill) Deliver(request,{});
    Emit(id,"request_end",record);return;
  }
  record->SetString("terminal","completed");record->SetDouble("elapsed_ms",(Number(args,"timestamp",request.started)-request.started)*1000);Emit(id,"request_end",record);
  const bool skill=request.skill && listening_ && request.epoch==state_.epoch();
  if(!skill && capture_id_.empty()) return;
  size_t count=0;for(const auto& [command,ticket]:bodies_) if(ticket.skill==skill) ++count;
  if(count>=(skill?8U:4U) || Number(args,"encodedDataLength")>1024*1024) {
    Unavailable(id,"body_budget");if(skill) Deliver(request,{});return;
  }
  auto parameters=CefDictionaryValue::Create();parameters->SetString("requestId",raw_id);
  const auto command=Method(target,"Network.getResponseBody",parameters);
  if(command) bodies_.emplace(CommandKey{target,command},BodyTicket{request,id,capture_id_,skill});
  else {Unavailable(id,"runtime_body_unavailable");if(skill) Deliver(request,{});}
}
void CooldownObserver::OnDevToolsMethodResult(CefRefPtr<CefBrowser>,int id,bool success,const void* data,size_t size) {
  CEF_REQUIRE_UI_THREAD();Result("",id,success,Object(data,size));
}
void CooldownObserver::Result(const std::string& target,int id,bool success,Dict args) {
  if(!browser_) return;
  const CommandKey key{target,id};
  auto control=controls_.find(key);
  if(control!=controls_.end()) {
    const auto kind=control->second;controls_.erase(control);
    if(kind==Control::Enable) {
      if(target.empty()) ready_=success;
      else if(auto child=targets_.find(target);child!=targets_.end()) child->second.ready=success;
      else return;
      if(success) {Tick();Ready(target);Attach(target);}
      else {Error(target,"Network.enable_failed");if(target.empty()) Reset();}
    } else if(!success) Error(target,"child_target_auto_attach_unavailable");
    return;
  }
  auto found=bodies_.find(key);if(found==bodies_.end()) return;
  const auto ticket=found->second;bodies_.erase(found);if(ticket.skill) ++completions_;
  if(!Eligible()) return;
  Tick();
  try {
    const bool available=success && args && args->HasKey("body");
    const auto body=available?Text(args,"body"):std::string{};
    if(ticket.skill) {
      if(!available || args->GetBool("base64Encoded")) Deliver(ticket.request,{});
      else {
        const auto snapshot=ParseCooldown(body);
        if(snapshot) Deliver(ticket.request,*snapshot);
        else if(ticket.request.expected || body.size()>1024*1024) Deliver(ticket.request,{});
      }
    }
    if(ticket.capture.empty() || ticket.capture!=capture_id_) return;
    if(!available) Unavailable(ticket.id,"runtime_body_unavailable");
    else Emit(ticket.id,"response_body",Object(CaptureBody(body,ticket.request.mime,args->GetBool("base64Encoded"))));
  } catch(...) {if(capture_) capture_->Loss(ticket.capture);if(ticket.skill) Deliver(ticket.request,{});}
}
}
