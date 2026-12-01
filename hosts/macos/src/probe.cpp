#include "probe.h"
#include "local_store.h"
#include "cooldown_observer.h"
#include "include/base/cef_callback.h"
#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/cef_devtools_message_observer.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_browser_view_delegate.h"
#include "include/views/cef_window.h"
#include "include/views/cef_window_delegate.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include <iostream>
#include <algorithm>
#include <map>
#include <set>
#include <vector>
namespace {
int exit_code = 1;
bool resume_profile = false;
bool local_storage_restored = false;
bool cookie_storage_restored = false;
bool cookie_bootstrap = false;
std::vector<CefRefPtr<CefBrowser>> browsers;
class Window : public CefWindowDelegate {
 public:
  explicit Window(CefRefPtr<CefBrowserView> view) : view_(view) {}
  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    window->AddChildView(view_); window->SetSize(CefSize(900, 700));
    window->SetTitle("StarryFish P0 — synthetic fixtures only"); window->Show();
    std::cout << "P0 appkit_window=" << NativeWindowIsVisible(window->GetWindowHandle()) << std::endl;
  }
  bool CanClose(CefRefPtr<CefWindow>) override {
    auto browser = view_->GetBrowser();
    return !browser || browser->GetHost()->TryCloseBrowser();
  }
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; }
 private:
  CefRefPtr<CefBrowserView> view_;
  IMPLEMENT_REFCOUNTING(Window);
};
class View : public CefBrowserViewDelegate {
 public:
  cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; }
 private:
  IMPLEMENT_REFCOUNTING(View);
};
// Web-origin fixtures exercise browser security outside extension host permissions.
class SecurityClient : public CefClient, public CefLifeSpanHandler, public CefLoadHandler,
    public CefRequestHandler, public CefResourceRequestHandler, public CefDevToolsMessageObserver {
 public:
  SecurityClient(std::string origin, bool popup = false) : origin_(std::move(origin)), popup_(popup) {
    const auto colon = origin_.rfind(':');
    cors_ = "http://fixture.starryfish.invalid:" + std::to_string(std::stoi(origin_.substr(colon + 1)) + 1);
    child_="http://child.fixture.invalid"+origin_.substr(colon);
  }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    browsers.push_back(browser);
    if (!popup_) {
      cooldown_ = new starryfish::mac::CooldownObserver(browser,
        [origin = origin_](const std::string& url) { return url == origin + "/security"; },
        [origin = origin_](const std::string& url) { return url == origin + "/cd/old" || url == origin + "/cd/new"; },
        [](const gbrowser::cooldown::Snapshot&) {},&capture_,7,
        [origin=origin_](const std::string& url){return url==origin+"/security";});
    }
    registration_ = browser->GetHost()->AddDevToolsMessageObserver(this);
    if (popup_) std::cout << "P0 popup_context=" << browser->GetHost()->GetRequestContext()->IsSame(CefRequestContext::GetGlobalContext()) << std::endl;
  }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
    if (cooldown_) { cooldown_->Detach(); cooldown_ = nullptr; }
    registration_ = nullptr;
    browsers.erase(std::remove_if(browsers.begin(), browsers.end(), [&](const auto& item) {
      return item->GetIdentifier() == browser->GetIdentifier();
    }), browsers.end());
    if (browsers.empty()) CefQuitMessageLoop();
  }
  bool OnBeforeBrowse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request, bool, bool) override {
    if(!popup_ && !frame->IsMain() && request->GetURL()==child_+"/capture-frame") return false;
    const bool allowed=request->GetURL()==origin_+(popup_?"/popup":"/security");
    if(allowed && frame->IsMain() && cooldown_) cooldown_->Reset();
    return !allowed;
  }
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
      CefRefPtr<CefRequest>, bool, bool, const CefString&, bool& disable) override { disable = false; return this; }
  cef_return_value_t OnBeforeResourceLoad(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest> request,
      CefRefPtr<CefCallback>) override {
    const auto url = request->GetURL().ToString();
    return url == origin_ + "/security" || url == origin_ + "/popup" || url == origin_ + "/csp-blocked" ||
      url == origin_ + "/cd/old" || url == origin_ + "/cd/new" ||
      url == origin_+"/capture-worker.js?slot=one" || url == origin_+"/capture-worker.js?slot=two" || url == origin_+"/capture-worker.js?slot=nested" || url == child_+"/capture-frame" ||
      url == origin_+"/capture-data?slot=one&token=synthetic-secret" || url == origin_+"/capture-data?slot=two&token=synthetic-secret" ||
      url == origin_+"/capture-data?slot=nested&token=synthetic-secret" || url == origin_+"/capture-slow?token=synthetic-secret" ||
      url == origin_+"/capture-data?slot=old-session&token=synthetic-secret" || url == origin_+"/capture-data?slot=after-session&token=synthetic-secret" ||
      url == origin_+"/capture-data?slot=after-navigation&token=synthetic-secret" || url == origin_+"/capture-data?slot=after-reconnect&token=synthetic-secret" ||
      url == origin_+"/capture-data?slot=root&token=synthetic-secret" || url == child_+"/capture-data?slot=frame&token=synthetic-secret" ||
      url == "ws"+origin_.substr(4)+"/ws?token=synthetic-secret" || url == "ws"+origin_.substr(4)+"/ws-fail?token=synthetic-secret" ||
      url == cors_ + "/cors" ? RV_CONTINUE : RV_CANCEL;
  }
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, int, const CefString& target,
      const CefString&, WindowOpenDisposition, bool gesture, const CefPopupFeatures&, CefWindowInfo&,
      CefRefPtr<CefClient>& client, CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool* no_access) override {
    if (popup_ || !gesture || frame->GetURL() != origin_ + "/security" || target != origin_ + "/popup") return true;
    client = new SecurityClient(origin_, true); *no_access = false;
    std::cout << "P0 popup_admitted=1" << std::endl; return false;
  }
  void Evaluate(CefRefPtr<CefBrowser> browser, const std::string& expression, bool gesture = false) {
    auto args = CefDictionaryValue::Create(); args->SetString("expression", expression);
    args->SetBool("returnByValue", true); args->SetBool("awaitPromise", true); args->SetBool("userGesture", gesture);
    command_ = browser->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", args);
  }
  void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int status) override {
    if(!frame->IsMain() || status!=200) return;
    if(navigation_pending_) {navigation_pending_=false;FixtureFetch(browser,"after-navigation");return;}
    if(started_) return;
    started_ = true;
    if (popup_) {
      Evaluate(browser, "({opener:!!window.opener && window.opener.location.origin===location.origin, cookie:document.cookie.split('; ').includes('starryfish_p0=synthetic')})");
    } else {
      StartCooldown(browser, 0);
    }
  }
  void StartCooldown(CefRefPtr<CefBrowser> browser, int attempt) {
    if (!browser->IsValid() || !cooldown_) return;
    if (!cooldown_->ready()) {
      if (attempt >= 50) { std::cout << "P0 cooldown_ready=0" << std::endl; exit_code = 1; CloseProbe(); return; }
      CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<SecurityClient> self, CefRefPtr<CefBrowser> target, int next) {
        self->StartCooldown(target, next);
      }, CefRefPtr<SecurityClient>(this), browser, attempt + 1), 100);
      return;
    }
    std::cout << "P0 cooldown_ready=1" << std::endl;
    browser->GetMainFrame()->ExecuteJavaScript("Promise.all(['/cd/old','/cd/new'].map(url=>fetch(url).then(r=>r.json())))", origin_ + "/security", 1);
    WaitCooldown(browser, 0);
  }
  void WaitCooldown(CefRefPtr<CefBrowser> browser, int attempt) {
    if (!browser->IsValid() || !cooldown_) return;
    if (cooldown_->completions() < 2 && attempt < 50) {
      CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<SecurityClient> self, CefRefPtr<CefBrowser> target, int next) {
        self->WaitCooldown(target, next);
      }, CefRefPtr<SecurityClient>(this), browser, attempt + 1), 100);
      return;
    }
    const bool passed = cooldown_->completions() == 2 && cooldown_->stale() == 1 && cooldown_->snapshot().cells[0][0] == 9;
    std::cout << "P0 cooldown_requests=" << (cooldown_->requests() == 2) << "\nP0 cooldown_bodies=" << (cooldown_->completions() == 2)
      << "\nP0 cooldown_latest=" << (cooldown_->snapshot().cells[0][0] == 9) << "\nP0 cooldown_stale=" << (cooldown_->stale() == 1) << std::endl;
    std::cout << "P0 cooldown_response_order=" << passed << std::endl;
    cooldown_->Reset();
    std::cout << "P0 cooldown_reset=" << (cooldown_->snapshot().cells[0][0] == gbrowser::cooldown::kUnknown) << std::endl;
    if (!passed) { exit_code = 1; CloseProbe(); return; }
    browser->GetMainFrame()->ExecuteJavaScript("fetch('/cd/old').then(r=>r.json())", origin_ + "/security", 1);
    ResetPending(browser, 0);
  }
  void ResetPending(CefRefPtr<CefBrowser> browser, int attempt) {
    if (!browser->IsValid() || !cooldown_) return;
    if (cooldown_->pending() == 0) {
      if (attempt >= 30) { std::cout << "P0 cooldown_pending_reset=0" << std::endl; exit_code = 1; CloseProbe(); return; }
      CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<SecurityClient> self, CefRefPtr<CefBrowser> target, int next) {
        self->ResetPending(target, next);
      }, CefRefPtr<SecurityClient>(this), browser, attempt + 1), 10);
      return;
    }
    cooldown_->Reset();
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<SecurityClient> self, CefRefPtr<CefBrowser> target) {
      if (!target->IsValid() || !self->cooldown_) return;
      const bool clean = self->cooldown_->completions() == 2 && self->cooldown_->snapshot().cells[0][0] == gbrowser::cooldown::kUnknown;
      std::cout << "P0 cooldown_pending_reset=" << clean << std::endl;
      if (!clean) { exit_code = 1; CloseProbe(); return; }
      self->StartWebSocket(target);
    }, CefRefPtr<SecurityClient>(this), browser), 600);
  }
  void StartWebSocket(CefRefPtr<CefBrowser> browser) {
    capture_.Call("gbf_capture_start","{}");cooldown_->Tick();
    const auto endpoint="ws"+origin_.substr(4);
    browser->GetMainFrame()->ExecuteJavaScript("(()=>{const s=new WebSocket('"+endpoint+"/ws?token=synthetic-secret');s.onopen=()=>{s.send(JSON.stringify({skill_cd:2,token:'synthetic-secret'}));s.send(new Uint8Array([1,2,3]));};s.onmessage=()=>{};const rejected=new WebSocket('"+endpoint+"/ws-fail?token=synthetic-secret');rejected.onerror=()=>{};})()",origin_+"/security",1);
    WaitWebSocket(browser,0);
  }
  void WaitWebSocket(CefRefPtr<CefBrowser> browser,int attempt,bool children=false) {
    if(!browser->IsValid() || !cooldown_) return;
    const auto id=capture_.Active();const auto encoded=capture_.Call("gbf_capture_read","{\"capture_id\":\""+id+"\"}");
    const auto parsed=CefParseJSON(encoded,JSON_PARSER_RFC);const auto records=parsed->GetDictionary()->GetList("records");
    std::map<std::string,unsigned> sockets;std::set<std::string> targets,failed;
    for(size_t i=0;i<records->GetSize();++i) {
      const auto item=records->GetDictionary(i);
      if(item->GetString("kind")=="websocket_handshake_response" && item->GetInt("status")==101) {
        sockets.emplace(item->GetString("request_id"),0);targets.insert(item->GetString("target_session"));
      }
    }
    bool identity=true;
    for(size_t i=0;i<records->GetSize();++i) {
      const auto item=records->GetDictionary(i);const auto kind=item->GetString("kind").ToString();
      if(kind.rfind("websocket_",0)!=0) continue;
      const auto target=item->GetString("target_session").ToString();
      identity=identity && item->GetString("capture_id")==id && item->GetInt("view_id")==7 && target.empty()!=children &&
          item->GetString("request_id").ToString()==target+":"+item->GetString("cdp_request_id").ToString();
      if(kind=="websocket_end" && item->GetString("terminal")=="failed") failed.insert(target);
      auto socket=sockets.find(item->GetString("request_id"));if(socket==sockets.end()) continue;
      auto& flags=socket->second;
      if(kind=="websocket_handshake_request") flags|=1;
      if(kind=="websocket_end" && item->GetString("terminal")=="closed") flags|=64;
      if(kind!="websocket_frame") continue;
      const auto fields=item->GetDictionary("gbf_cd_extraction");const auto json=item->GetDictionary("json");
      if(item->GetString("direction")=="sent" && json && json->GetInt("skill_cd")==2 && json->GetString("token")=="[REDACTED]") flags|=2;
      if(item->GetString("direction")=="received" && json && json->GetInt("skill_cd")==8 && json->GetString("token")=="[REDACTED]") flags|=4;
      if(fields && fields->GetString("format")=="prefixed_json" && fields->GetInt("field_count")==1 && fields->GetString("semantics")=="unverified_candidates") flags|=8;
      if(item->GetString("direction")=="received" && item->GetInt("opcode")==2 && item->GetBool("body_unavailable") && item->GetString("encoding")=="base64_withheld") flags|=16;
      if(item->GetString("direction")=="received" && item->GetString("reason")=="unstructured_body" && fields && fields->GetString("state")=="unrecognized_frame") flags|=32;
    }
    const size_t expected=children?2:1;
    const bool passed=sockets.size()==expected && targets.size()==expected && failed==targets && identity &&
        std::all_of(sockets.begin(),sockets.end(),[](const auto& value){return value.second==127;}) &&
        encoded.find("synthetic-secret")==encoded.npos && encoded.find("synthetic-binary-secret")==encoded.npos && encoded.find("synthetic-opaque-secret")==encoded.npos &&
        encoded.find("c3ludGhldGljLWJpbmFyeS1zZWNyZXQ=")==encoded.npos && cooldown_->snapshot().cells[0][0]==gbrowser::cooldown::kUnknown;
    if(!passed && attempt<50) {
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<SecurityClient> self,CefRefPtr<CefBrowser> target,int next,bool child){self->WaitWebSocket(target,next,child);},CefRefPtr<SecurityClient>(this),browser,attempt+1,children),100);return;
    }
    std::cout<<"P0 "<<(children?"child_websocket_capture":"websocket_capture")<<"="<<passed<<std::endl;
    if(!passed) {std::cout<<"P0 websocket_diagnostic="<<children<<","<<sockets.size()<<","<<targets.size()<<","<<failed.size()<<","<<identity<<std::endl;exit_code=1;CloseProbe();return;}
    if(children) {
      browser->GetMainFrame()->ExecuteJavaScript("captureWorkers[0].postMessage('slow');",origin_+"/security",1);WaitChildPending(browser,0);
    } else {capture_.Stop();capture_.Clear();cooldown_->Tick();StartChildren(browser);}
  }
  void StartChildren(CefRefPtr<CefBrowser> browser) {
    capture_.Call("gbf_capture_start","{}");cooldown_->Tick();
    browser->GetMainFrame()->ExecuteJavaScript("window.captureWorkers=['one','two'].map(slot=>new Worker('/capture-worker.js?slot='+slot));window.captureFrame=document.createElement('iframe');captureFrame.src='"+child_+"/capture-frame';document.body.append(captureFrame);",origin_+"/security",1);
    WaitChildren(browser,0,0);
  }
  void WaitChildren(CefRefPtr<CefBrowser> browser,int attempt,int stage) {
    if(!browser->IsValid() || !cooldown_) return;
    const auto id=capture_.Active();const auto encoded=capture_.Call("gbf_capture_read","{\"capture_id\":\""+id+"\",\"limit\":100}");
    const auto parsed=CefParseJSON(encoded,JSON_PARSER_RFC);const auto records=parsed->GetDictionary()->GetList("records");
    std::set<std::string> ready,complete;std::map<std::string,std::string> targets;
    bool clean=encoded.find("synthetic-secret")==encoded.npos;
    for(size_t i=0;i<records->GetSize();++i) {
      const auto item=records->GetDictionary(i);const auto kind=item->GetString("kind");const auto target=item->GetString("target_session").ToString();
      if(kind=="observer_ready" && !target.empty()) ready.insert(target);
      if(kind!="response_body") continue;
      const auto json=item->GetDictionary("json");if(!json || !json->HasKey("fixture")) continue;
      const auto role=json->GetString("fixture").ToString();
      clean=clean && item->GetInt("view_id")==7 && item->GetString("capture_id")==id && json->GetString("token")=="[REDACTED]" &&
          item->GetString("request_id").ToString()==target+":"+item->GetString("cdp_request_id").ToString();
      targets[role]=target;complete.insert(role);
    }
    if(stage==0 && ready.size()==3) {
      browser->GetMainFrame()->ExecuteJavaScript("captureWorkers[0].postMessage('nest');",origin_+"/security",1);stage=1;
    }
    if(stage==1 && ready.size()==4) {
      browser->GetMainFrame()->ExecuteJavaScript("captureWorkers.forEach(w=>w.postMessage('start'));captureFrame.contentWindow.postMessage('start','"+child_+"');fetch('/capture-data?slot=root&token=synthetic-secret').then(r=>r.json());",origin_+"/security",1);stage=2;
    }
    const bool passed=stage==2 && ready.size()==4 && complete==std::set<std::string>{"one","two","nested","frame","root"} && clean &&
        targets["root"].empty() && !targets["one"].empty() && !targets["two"].empty() && !targets["frame"].empty() &&
        std::set<std::string>{targets["one"],targets["two"],targets["nested"],targets["frame"]}==ready;
    if(!passed && attempt<50) {
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<SecurityClient> self,CefRefPtr<CefBrowser> target,int next,int current){self->WaitChildren(target,next,current);},CefRefPtr<SecurityClient>(this),browser,attempt+1,stage),100);return;
    }
    std::cout<<"P0 child_capture="<<passed<<std::endl;
    if(!passed) {std::cout<<"P0 child_diagnostic="<<ready.size()<<","<<complete.size()<<","<<stage<<","<<clean<<std::endl;exit_code=1;CloseProbe();return;}
    capture_.Stop();capture_.Clear();capture_.Call("gbf_capture_start","{}");cooldown_->Tick();
    browser->GetMainFrame()->ExecuteJavaScript("captureWorkers[0].postMessage('socket');captureFrame.contentWindow.postMessage('socket','"+child_+"');",origin_+"/security",1);
    WaitWebSocket(browser,0,true);
  }
  void WaitChildPending(CefRefPtr<CefBrowser> browser,int attempt) {
    if(!browser->IsValid() || !cooldown_) return;
    const auto id=capture_.Active();const auto encoded=capture_.Call("gbf_capture_read","{\"capture_id\":\""+id+"\",\"limit\":100}");
    const auto parsed=CefParseJSON(encoded,JSON_PARSER_RFC);const auto records=parsed->GetDictionary()->GetList("records");
    for(size_t i=0;i<records->GetSize();++i) {
      const auto item=records->GetDictionary(i);
      if(item->GetString("kind")=="request" && item->GetString("url").ToString().find("/capture-slow?")!=std::string::npos) child_pending_=item->GetString("request_id");
    }
    if(child_pending_.empty() && attempt<50) {
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<SecurityClient> self,CefRefPtr<CefBrowser> target,int next){self->WaitChildPending(target,next);},CefRefPtr<SecurityClient>(this),browser,attempt+1),10);return;
    }
    if(child_pending_.empty()) {std::cout<<"P0 child_detach=0"<<std::endl;exit_code=1;CloseProbe();return;}
    browser->GetMainFrame()->ExecuteJavaScript("captureWorkers.forEach(w=>w.terminate());captureFrame.remove();",origin_+"/security",1);
    CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<SecurityClient> self,CefRefPtr<CefBrowser> target){self->WaitChildDetach(target,0);},CefRefPtr<SecurityClient>(this),browser),650);
  }
  void WaitChildDetach(CefRefPtr<CefBrowser> browser,int attempt) {
    if(!browser->IsValid() || !cooldown_) return;
    const auto id=capture_.Active();const auto encoded=capture_.Call("gbf_capture_read","{\"capture_id\":\""+id+"\",\"limit\":100}");
    const auto parsed=CefParseJSON(encoded,JSON_PARSER_RFC);const auto records=parsed->GetDictionary()->GetList("records");std::set<std::string> detached;
    bool ended=false,late=false;
    for(size_t i=0;i<records->GetSize();++i) {
      const auto item=records->GetDictionary(i);const auto kind=item->GetString("kind");
      if(kind=="observer_detached") detached.insert(item->GetString("target_session"));
      if(item->GetString("request_id")!=child_pending_) continue;
      ended|=kind=="request_end" && (item->GetString("terminal")=="detached" || item->GetString("terminal")=="canceled");
      late|=kind=="response_body" && item->HasKey("json");
    }
    const bool passed=detached.size()==4 && ended && !late;
    if(!passed && attempt<50) {
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<SecurityClient> self,CefRefPtr<CefBrowser> target,int next){self->WaitChildDetach(target,next);},CefRefPtr<SecurityClient>(this),browser,attempt+1),100);return;
    }
    std::cout<<"P0 child_detach="<<passed<<std::endl;
    if(!passed) {std::cout<<"P0 child_detach_diagnostic="<<detached.size()<<","<<ended<<","<<late<<std::endl;exit_code=1;CloseProbe();return;}
    capture_.Stop();capture_.Clear();cooldown_->Tick();StartCaptureLifecycle(browser);
  }
  void FixtureFetch(CefRefPtr<CefBrowser> browser,const std::string& slot) {
    browser->GetMainFrame()->ExecuteJavaScript("fetch('/capture-data?slot="+slot+"&token=synthetic-secret').then(r=>r.json())",origin_+"/security",1);
  }
  void StartCaptureLifecycle(CefRefPtr<CefBrowser> browser) {
    capture_.Call("gbf_capture_start","{}");cooldown_->Tick();race_capture_=capture_.Active();race_mode_=1;race_request_.clear();
    FixtureFetch(browser,"old-session");WaitCaptureLifecycle(browser,1,0);
  }
  void OnDevToolsEvent(CefRefPtr<CefBrowser> browser,const CefString& method,const void* data,size_t size) override {
    if(!race_mode_ || !cooldown_ || size>2*1024*1024) return;
    const auto parsed=CefParseJSON(CefString(static_cast<const char*>(data),size),JSON_PARSER_RFC);
    if(!parsed || parsed->GetType()!=VTYPE_DICTIONARY) return;
    const auto args=parsed->GetDictionary();const auto request=args->GetDictionary("request");
    if(method=="Network.requestWillBeSent" && request) {
      const auto url=request->GetString("url").ToString();
      if(race_mode_==1 && url==origin_+"/capture-data?slot=old-session&token=synthetic-secret") race_request_=args->GetString("requestId");
      if(race_mode_==2 && url==origin_+"/capture-slow?token=synthetic-secret") race_request_=args->GetString("requestId");
    }
    if(race_mode_==2 && method=="Network.responseReceived" && !race_request_.empty() && args->GetString("requestId")==race_request_) {
      if(cooldown_->pending()==0) {std::cout<<"P0 capture_navigation=0"<<std::endl;exit_code=1;CloseProbe();return;}
      race_mode_=0;navigation_pending_=true;browser->Reload();
    }
    if(race_mode_==1 && method=="Network.loadingFinished" && !race_request_.empty() && args->GetString("requestId")==race_request_) {
      // Registered after the capture observer: its body command has already been issued.
      if(cooldown_->pending_bodies()==0) {std::cout<<"P0 capture_session_race=0"<<std::endl;exit_code=1;CloseProbe();return;}
      race_mode_=0;capture_.Stop();capture_.Clear();capture_.Call("gbf_capture_start","{}");cooldown_->Tick();FixtureFetch(browser,"after-session");
    }
  }
  void WaitCaptureLifecycle(CefRefPtr<CefBrowser> browser,int phase,int attempt) {
    if(!browser->IsValid() || !cooldown_) return;
    cooldown_->Tick();
    const auto id=capture_.Active();const auto encoded=capture_.Call("gbf_capture_read","{\"capture_id\":\""+id+"\",\"limit\":100}");
    const auto parsed=CefParseJSON(encoded,JSON_PARSER_RFC);const auto records=parsed->GetDictionary()->GetList("records");
    const std::string role=phase==1?"after-session":phase==2?"after-navigation":"after-reconnect";
    bool body=false,old=false,reset=false,disconnected=false,ready=false;
    for(size_t i=0;i<records->GetSize();++i) {
      const auto item=records->GetDictionary(i);const auto kind=item->GetString("kind");
      reset|=kind=="observer_reset";disconnected|=kind=="observer_error" && item->GetString("reason")=="devtools_agent_detached";
      ready|=disconnected && kind=="observer_ready";
      if(kind!="response_body") continue;
      const auto json=item->GetDictionary("json");if(!json) continue;
      body|=json->GetString("fixture")==role && json->GetString("token")=="[REDACTED]" && item->GetString("capture_id")==id;
      old|=(phase==1 && json->GetString("fixture")=="old-session") || (phase==2 && json->GetBool("late"));
    }
    const bool passed=body && !old && encoded.find("synthetic-secret")==encoded.npos &&
        (phase==1?id!=race_capture_:phase==2?reset && !navigation_pending_:disconnected && ready && cooldown_->ready());
    if(!passed && attempt<50) {
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<SecurityClient> self,CefRefPtr<CefBrowser> target,int current,int next){self->WaitCaptureLifecycle(target,current,next);},CefRefPtr<SecurityClient>(this),browser,phase,attempt+1),100);return;
    }
    const auto name=phase==1?"capture_session_race":phase==2?"capture_navigation":"capture_reconnect_fixture";
    std::cout<<"P0 "<<name<<"="<<passed<<std::endl;
    if(!passed) {std::cout<<"P0 capture_lifecycle_diagnostic="<<phase<<","<<body<<old<<reset<<disconnected<<ready<<std::endl;exit_code=1;CloseProbe();return;}
    if(phase==1) {
      race_mode_=2;race_request_.clear();
      browser->GetMainFrame()->ExecuteJavaScript("fetch('/capture-slow?token=synthetic-secret').catch(()=>{})",origin_+"/security",1);
      // Wait beyond the fixture response delay before checking for old content.
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<SecurityClient> self,CefRefPtr<CefBrowser> target){self->WaitCaptureLifecycle(target,2,0);},CefRefPtr<SecurityClient>(this),browser),650);
    } else if(phase==2) {
      reconnect_command_=browser->GetHost()->ExecuteDevToolsMethod(0,"Network.disable",nullptr);
    } else {capture_.Stop();capture_.Clear();cooldown_->Tick();CheckWebSecurity(browser);}
  }
  void WaitReconnect(CefRefPtr<CefBrowser> browser,int attempt) {
    if(!browser->IsValid() || !cooldown_) return;
    cooldown_->Tick();
    if(!cooldown_->ready() && attempt<50) {
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<SecurityClient> self,CefRefPtr<CefBrowser> target,int next){self->WaitReconnect(target,next);},CefRefPtr<SecurityClient>(this),browser,attempt+1),100);return;
    }
    if(!cooldown_->ready()) {std::cout<<"P0 capture_reconnect_fixture=0"<<std::endl;exit_code=1;CloseProbe();return;}
    FixtureFetch(browser,"after-reconnect");WaitCaptureLifecycle(browser,3,0);
  }
  bool OnDevToolsMessage(CefRefPtr<CefBrowser>,const void* data,size_t size) override {
    // This observer owns only root Runtime commands; child traffic has a separate router.
    if(size>2*1024*1024) return true;
    const auto parsed=CefParseJSON(CefString(static_cast<const char*>(data),size),JSON_PARSER_RFC);
    return parsed && parsed->GetType()==VTYPE_DICTIONARY && parsed->GetDictionary()->HasKey("sessionId");
  }
  void CheckWebSecurity(CefRefPtr<CefBrowser> browser) {
    Evaluate(browser, "(async()=>{let cors=false,csp=false;try{await fetch('" + cors_ +
        "/cors')}catch{cors=true}const m=document.createElement('meta');m.httpEquiv='Content-Security-Policy';m.content=\"connect-src 'none'\";document.head.append(m);try{await fetch('/csp-blocked')}catch{csp=true}return {cors,csp};})()");
  }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser, int id, bool success, const void* data, size_t size) override {
    if(id==reconnect_command_ && reconnect_command_) {
      reconnect_command_=0;
      if(!success) {std::cout<<"P0 capture_reconnect_fixture=0"<<std::endl;exit_code=1;CloseProbe();return;}
      // CEF has no public agent-disconnect operation. Disable Network on the real
      // target, then inject only the notification to exercise subscription recovery.
      cooldown_->OnDevToolsAgentDetached(browser);WaitReconnect(browser,0);return;
    }
    if (id != command_) return;
    auto parsed = CefParseJSON(CefString(static_cast<const char*>(data), size), JSON_PARSER_RFC);
    auto dict = parsed && parsed->GetType() == VTYPE_DICTIONARY ? parsed->GetDictionary() : nullptr;
    auto result = dict ? dict->GetDictionary("result") : nullptr;
    auto value = result ? result->GetDictionary("value") : nullptr;
    bool passed = success && dict && !dict->HasKey("exceptionDetails") && value;
    if (popup_) {
      passed = passed && value->GetBool("opener") && value->GetBool("cookie");
      std::cout << "P0 popup_opener_cookie=" << passed << std::endl;
      if (!passed) exit_code = 1;
      CefPostDelayedTask(TID_UI, base::BindOnce([] { CloseProbe(); }), 250);
    } else {
      passed = passed && value->GetBool("cors") && value->GetBool("csp");
      std::cout << "P0 web_cors_csp=" << passed << std::endl;
      if (!passed) { exit_code = 1; CloseProbe(); return; }
      Evaluate(browser, "window.open('" + origin_ + "/popup','starryfish-synthetic','popup'); void 0", true);
      command_ = 0; // Only the child reports opener/cookie facts; no page object is exported.
    }
  }
 private:
  std::string origin_, cors_,child_,child_pending_;
  bool popup_, started_ = false;
  int command_=0,race_mode_=0,reconnect_command_=0;
  bool navigation_pending_=false;
  std::string race_capture_,race_request_;
  starryfish::mac::CaptureSession capture_;
  CefRefPtr<CefRegistration> registration_;
  CefRefPtr<starryfish::mac::CooldownObserver> cooldown_;
  IMPLEMENT_REFCOUNTING(SecurityClient);
};
void StartSecurityProbe(const std::string& origin) {
  auto view = CefBrowserView::CreateBrowserView(new SecurityClient(origin), origin + "/security",
    CefBrowserSettings(), nullptr, CefRequestContext::GetGlobalContext(), new View);
  CefWindow::CreateTopLevelWindow(new Window(view));
}
class Client : public CefClient, public CefLifeSpanHandler, public CefLoadHandler,
               public CefRequestHandler, public CefResourceRequestHandler,
               public CefDevToolsMessageObserver, public CefDownloadHandler {
 public:
  Client(std::string extension_url, std::string origin, std::string script, std::string downloads, bool probe = true)
      : extension_url_(std::move(extension_url)), origin_(std::move(origin)), script_(std::move(script)), probe_(probe),
        downloads_(std::make_shared<starryfish::mac::PrivateDirectory>(downloads)) {
    const auto colon = origin_.rfind(':');
    tls_origin_ = "https://fixture.starryfish.invalid:" + std::to_string(std::stoi(origin_.substr(colon+1))+3);
  }
  void Send(CefRefPtr<CefBrowser> browser, int tag, const char* method, CefRefPtr<CefDictionaryValue> args) {
    // Browser-side CDP errors can reply synchronously. Leave the observer stack
    // and register the ID first, including for deliberately rejected commands.
    CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<Client> self, CefRefPtr<CefBrowser> target,
        int tag, std::string method, CefRefPtr<CefDictionaryValue> parameters) {
      if (!target->IsValid() || !self->registration_) return;
      const int request = ++self->next_command_;
      self->commands_[request] = tag;
      if (target->GetHost()->ExecuteDevToolsMethod(request, method, parameters) != request) {
        self->commands_.erase(request);
        std::cout << "P0 command_submission=0" << std::endl;
        exit_code = 1; CloseProbe();
      }
    }, CefRefPtr<Client>(this), browser, tag, std::string(method), args));
  }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
  bool CanDownload(CefRefPtr<CefBrowser>, const CefString& url, const CefString& method) override {
    return probe_ && method == "GET" && (url == origin_ + "/download" || url == origin_ + "/download-cancel");
  }
  bool OnBeforeDownload(CefRefPtr<CefBrowser>, CefRefPtr<CefDownloadItem> item, const CefString&,
      CefRefPtr<CefBeforeDownloadCallback> callback) override {
    if (!probe_ || (item->GetURL() != origin_ + "/download" && item->GetURL() != origin_ + "/download-cancel")) return true;
    try {
      downloads_->Verify();
      // The synthetic target is in a fresh private directory; ignore server filenames.
      const auto leaf = item->GetURL() == origin_ + "/download" ? "complete.bin" : "cancel.bin";
      if (downloads_->Read(leaf)) return true;
      callback->Continue((downloads_->path() / leaf).string(), false);
    } catch (...) { std::cout << "P0 download_target=0" << std::endl; }
    return true;
  }
  void OnDownloadUpdated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item,
      CefRefPtr<CefDownloadItemCallback> callback) override {
    if (!probe_) { callback->Cancel(); return; }
    if (item->GetURL() == origin_ + "/download" && item->IsComplete() && !download_complete_) {
      download_complete_ = true;
      std::cout << "P0 download_complete=1" << std::endl;
      browser->GetHost()->StartDownload(origin_ + "/download-cancel");
    }
    if (item->GetURL() == origin_ + "/download-cancel") {
      if (item->IsInProgress()) callback->Cancel();
      if (item->IsCanceled() && !download_canceled_) {
        download_canceled_ = true;
        std::cout << "P0 download_canceled=1" << std::endl;
        StartSecurityProbe(origin_);
      }
    }
  }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    browsers.push_back(browser);
    if (!probe_) {
      CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> extra) { extra->GetHost()->CloseBrowser(true); }, browser));
      return;
    }
    std::cout << "P0 runtime_chrome=" << (browser->GetHost()->GetRuntimeStyle() == CEF_RUNTIME_STYLE_CHROME) << std::endl;
    registration_ = browser->GetHost()->AddDevToolsMessageObserver(this);
    Send(browser, 1, "Network.enable", nullptr);
    auto urls = CefListValue::Create(); urls->SetString(0, origin_ + "/");
    auto cookie_args = CefDictionaryValue::Create(); cookie_args->SetList("urls", urls);
    Send(browser, 10, "Network.getCookies", cookie_args);

  }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
    std::cout << "P0 browser_closed=1" << std::endl;
    registration_ = nullptr;
    browsers.erase(std::remove_if(browsers.begin(), browsers.end(), [&](const auto& item) {
      return item->GetIdentifier() == browser->GetIdentifier();
    }), browsers.end());
    if (browsers.empty()) CefQuitMessageLoop();
  }
  bool Allowed(const std::string& url) const {
    return url == "about:blank" || url.rfind(extension_url_, 0) == 0 || url.rfind(origin_ + "/", 0) == 0 || url.rfind(tls_origin_ + "/", 0) == 0;
  }
  bool OnBeforeBrowse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest> request, bool, bool) override {
    return !Allowed(request->GetURL());
  }
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
      CefRefPtr<CefRequest>, bool, bool, const CefString&, bool& disable_default_handling) override {
    disable_default_handling = false; return this;
  }
  cef_return_value_t OnBeforeResourceLoad(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
      CefRefPtr<CefRequest> request, CefRefPtr<CefCallback>) override {
    return Allowed(request->GetURL()) ? RV_CONTINUE : RV_CANCEL;
  }
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString&,
      const CefString&, WindowOpenDisposition, bool, const CefPopupFeatures&, CefWindowInfo&,
      CefRefPtr<CefClient>&, CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override { return true; }
  void OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, ErrorCode code, const CefString&, const CefString&) override {
    if (probe_ && frame->IsMain() && code != ERR_ABORTED) last_load_error_ = code;
  }
  void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int) override {
    if (probe_ && frame->IsMain() && storage_boundary_ && !storage_boundary_submitted_ &&
        frame->GetURL() == origin_ + "/storage-boundary") {
      storage_boundary_submitted_ = true;
      Send(browser, 39, "Extensions.getStorageItems", StorageArgs(true));
      return;
    }
    if (!probe_ || !frame->IsMain() || started_ || frame->GetURL() != extension_url_ + "options.html") return;
    started_ = true;
    auto params = CefDictionaryValue::Create();
    const auto id = extension_url_.substr(19, 32);
    params->SetString("expression", "Boolean(globalThis.chrome?.runtime?.id==='" + id +
      "' && chrome.proxy && chrome.runtime.getManifest().version==='3.5.2')");
    params->SetBool("returnByValue", true);
    Send(browser, 3, "Runtime.evaluate", params);
  }
  CefRefPtr<CefDictionaryValue> StorageArgs(bool keys = false) const {
    auto args = CefDictionaryValue::Create();
    args->SetString("id", extension_url_.substr(19, 32));
    args->SetString("storageArea", "local");
    if (keys) {
      auto names = CefListValue::Create();
      names->SetString(0, "__starryfishBackupFixture");
      names->SetString(1, "__starryfishBackupTemporary");
      args->SetList("keys", names);
    }
    return args;
  }
  CefRefPtr<CefDictionaryValue> StorageValues(bool page, bool temporary) const {
    // Only fixed synthetic values in an isolated P0 root; never export live extension data.
    auto values = CefParseJSON(R"({"__starryfishBackupFixture":{"schema":1,"text":"中文🍀\u0000end","values":[null,true,42,1.25,{},[]]}})", JSON_PARSER_RFC)->GetDictionary();
    values->GetDictionary("__starryfishBackupFixture")->SetString("writer", page ? "page" : "native");
    if (temporary) values->SetString("__starryfishBackupTemporary", "temporary");
    return values;
  }
  void StorageResult(CefRefPtr<CefBrowser> browser, int step, bool success, const void* data, size_t size) {
    auto parsed = size <= 65536 ? CefParseJSON(CefString(static_cast<const char*>(data), size), JSON_PARSER_RFC) : nullptr;
    auto result = parsed && parsed->GetType() == VTYPE_DICTIONARY ? parsed->GetDictionary() : nullptr;
    bool valid = success && result;
    const char* observation = "storage_native_write";
    if (step == 30 || step == 32 || step == 34 || step == 36) {
      auto values = result ? result->GetDictionary("data") : nullptr;
      auto expected = step == 30 && !resume_profile ? CefDictionaryValue::Create() :
          StorageValues(step == 34 || step == 36 || (step == 30 && resume_profile), step == 32 || step == 34);
      valid = valid && values && values->IsEqual(expected);
      observation = step == 30 ? "storage_native_persistence" : step == 32 ? "storage_native_roundtrip" :
          step == 34 ? "storage_page_write_readback" : "storage_native_remove_readback";
    } else if (step == 33) {
      auto value = result ? result->GetDictionary("result") : nullptr;
      valid = valid && !result->HasKey("exceptionDetails") && value && value->GetBool("value");
      observation = "storage_page_api_interop";
    } else if (step == 35) {
      observation = "storage_native_remove";
    } else if (step >= 37) {
      valid = !success && result && result->GetType("code") == VTYPE_INT &&
          result->GetType("message") == VTYPE_STRING;
      observation = step == 37 ? "storage_unknown_extension_rejected" : step == 38 ?
          "storage_invalid_area_rejected" : "storage_web_target_rejected";
    }
    std::cout << "P0 " << observation << "=" << valid << std::endl;
    if (!valid) { exit_code = 1; CloseProbe(); return; }
    auto args = StorageArgs();
    switch (step) {
      case 30:
        args->SetDictionary("values", StorageValues(false, true));
        Send(browser, 31, "Extensions.setStorageItems", args); break;
      case 31: case 33: case 35:
        Send(browser, step + 1, "Extensions.getStorageItems", StorageArgs(true)); break;
      case 32:
        args = CefDictionaryValue::Create();
        args->SetString("expression", "(async()=>{const v=await chrome.storage.local.get(['__starryfishBackupFixture','__starryfishBackupTemporary']);if(v.__starryfishBackupFixture?.writer!=='native'||v.__starryfishBackupTemporary!=='temporary')return false;v.__starryfishBackupFixture.writer='page';await chrome.storage.local.set({__starryfishBackupFixture:v.__starryfishBackupFixture});return true;})()");
        args->SetBool("awaitPromise", true); args->SetBool("returnByValue", true);
        Send(browser, 33, "Runtime.evaluate", args); break;
      case 34: {
        auto keys = CefListValue::Create(); keys->SetString(0, "__starryfishBackupTemporary");
        args->SetList("keys", keys);
        Send(browser, 35, "Extensions.removeStorageItems", args); break;
      }
      case 36:
        args->SetString("id", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
        Send(browser, 37, "Extensions.getStorageItems", args); break;
      case 37:
        args->SetString("storageArea", "starryfish-invalid-area");
        Send(browser, 38, "Extensions.getStorageItems", args); break;
      case 38:
        storage_boundary_ = true;
        browser->GetMainFrame()->LoadURL(origin_ + "/storage-boundary"); break;
      case 39:
        Send(browser, 40, "DOMStorage.getDOMStorageItems", DomStorageArgs()); break;
    }
  }
  CefRefPtr<CefDictionaryValue> DomStorageArgs() const {
    auto args = CefDictionaryValue::Create(), storage = CefDictionaryValue::Create();
    storage->SetString("securityOrigin", origin_); storage->SetBool("isLocalStorage", true);
    args->SetDictionary("storageId", storage);
    return args;
  }
  std::string DomStorageValue() const {
    return std::string("synthetic-script-setting:中文🍀\n\0end", sizeof("synthetic-script-setting:中文🍀\n\0end") - 1);
  }
  void DomStorageResult(CefRefPtr<CefBrowser> browser, int step, bool success, const void* data, size_t size) {
    auto parsed = size <= 65536 ? CefParseJSON(CefString(static_cast<const char*>(data), size), JSON_PARSER_RFC) : nullptr;
    auto result = parsed && parsed->GetType() == VTYPE_DICTIONARY ? parsed->GetDictionary() : nullptr;
    bool valid = success && result;
    const char* observation = step == 41 ? "dom_storage_write" : step == 43 ? "dom_storage_remove" : "dom_storage_restore";
    if (step == 40 || step == 42 || step == 44 || step == 46) {
      auto entries = result ? result->GetList("entries") : nullptr;
      const bool empty = step == 44 || (step == 40 && !resume_profile && !local_storage_restored);
      valid = valid && entries && entries->GetSize() == (empty ? 0u : 1u);
      if (valid && !empty) {
        auto pair = entries->GetList(0);
        valid = pair && pair->GetSize() == 2 && pair->GetString(0) == "__starryfishScriptFixture" &&
            pair->GetString(1).ToString() == DomStorageValue();
      }
      observation = step == 40 ? "dom_storage_persistence" : step == 42 ? "dom_storage_roundtrip" :
          step == 44 ? "dom_storage_remove_readback" : "dom_storage_restore_readback";
      if (step == 40 && local_storage_restored) std::cout << "P0 dom_storage_restored_initial=" << valid << std::endl;
    } else if (step == 47) {
      auto value = result ? result->GetDictionary("result") : nullptr;
      valid = valid && !result->HasKey("exceptionDetails") && value && value->GetBool("value");
      observation = "dom_storage_page_interop";
    } else if (step == 48) {
      valid = !success && result && result->GetType("code") == VTYPE_INT && result->GetType("message") == VTYPE_STRING;
      observation = "dom_storage_foreign_origin_rejected";
    }
    std::cout << "P0 " << observation << "=" << valid << std::endl;
    if (!valid) { exit_code = 1; CloseProbe(); return; }
    auto args = DomStorageArgs();
    switch (step) {
      case 40: case 44:
        args->SetString("key", "__starryfishScriptFixture"); args->SetString("value", DomStorageValue());
        Send(browser, step + 1, "DOMStorage.setDOMStorageItem", args); break;
      case 41: case 43: case 45:
        Send(browser, step + 1, "DOMStorage.getDOMStorageItems", args); break;
      case 42:
        args->SetString("key", "__starryfishScriptFixture");
        Send(browser, 43, "DOMStorage.removeDOMStorageItem", args); break;
      case 46: {
        auto expected = CefValue::Create(); expected->SetString(DomStorageValue());
        args = CefDictionaryValue::Create(); args->SetBool("returnByValue", true);
        args->SetString("expression", "localStorage.getItem('__starryfishScriptFixture')===" + CefWriteJSON(expected, JSON_WRITER_DEFAULT).ToString());
        Send(browser, 47, "Runtime.evaluate", args); break;
      }
      case 47:
        args->GetDictionary("storageId")->SetString("securityOrigin", "http://unrelated.fixture.invalid");
        Send(browser, 48, "DOMStorage.getDOMStorageItems", args); break;
      case 48:
        storage_done_ = true; storage_boundary_ = false; started_ = false;
        browser->GetMainFrame()->LoadURL(extension_url_ + "options.html"); break;
    }
  }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser, int id, bool success, const void* data, size_t size) override {
    auto command = commands_.find(id);
    if (command == commands_.end()) return;
    id = command->second;
    commands_.erase(command);
    if (id >= 30 && id <= 39) { StorageResult(browser, id, success, data, size); return; }
    if (id >= 40 && id <= 48) { DomStorageResult(browser, id, success, data, size); return; }
    if (id == 1) { std::cout << "P0 network_enable=" << success << std::endl; return; }
    if (id == 10) {
      auto parsed = CefParseJSON(CefString(static_cast<const char*>(data), size), JSON_PARSER_RFC);
      auto dict = parsed && parsed->GetType() == VTYPE_DICTIONARY ? parsed->GetDictionary() : nullptr;
      auto cookies = dict ? dict->GetList("cookies") : nullptr;
      bool valid = success && cookies && cookies->GetSize() == (cookie_storage_restored ? 2u : resume_profile ? 1u : 0u);
      bool durable = false, session = false;
      if (success && cookies && (resume_profile || cookie_storage_restored)) {
        for (size_t i = 0; i < cookies->GetSize(); ++i) {
          auto cookie = cookies->GetDictionary(i); if (!cookie) { valid = false; break; }
          if (cookie->GetString("name") == "starryfish_p0") {
            valid = valid && !durable && cookie->GetString("value") == "synthetic" && !cookie->GetBool("session"); durable = true;
          } else {
            valid = valid && cookie_storage_restored && !session && cookie->GetString("name") == "ws_fixture" &&
                cookie->GetString("value") == "synthetic-secret" && cookie->GetBool("session") && cookie->GetBool("httpOnly"); session = true;
          }
        }
        valid = valid && durable && (session == cookie_storage_restored);
      }
      std::cout << "P0 cookie_state=" << valid << std::endl;
      if (cookie_storage_restored) {
        std::cout << "P0 cookie_restored_initial=" << valid << std::endl;
        std::cout << "P0 cookie_restored_initial_persistent=" << durable << std::endl;
        std::cout << "P0 cookie_restored_initial_session=" << session << std::endl;
      }
      if (valid && !resume_profile && !cookie_storage_restored) {
        auto args = CefDictionaryValue::Create();
        args->SetString("url", origin_ + "/"); args->SetString("name", "starryfish_p0");
        args->SetString("value", "synthetic"); args->SetDouble("expires", 2147480000);
        Send(browser, 11, "Network.setCookie", args);
      }
      return;
    }
    if (id == 11) {
      auto parsed = CefParseJSON(CefString(static_cast<const char*>(data), size), JSON_PARSER_RFC);
      const bool written = success && parsed && parsed->GetType() == VTYPE_DICTIONARY &&
        parsed->GetDictionary()->GetBool("success");
      std::cout << "P0 cookie_write=" << written << std::endl; return;
    }
    if (id == 20) { std::cout << "P0 canceled_body_unavailable=" << !success << std::endl; return; }
    if (id == 3) {
      auto parsed = CefParseJSON(CefString(static_cast<const char*>(data), size), JSON_PARSER_RFC);
      auto dict = parsed && parsed->GetType() == VTYPE_DICTIONARY ? parsed->GetDictionary() : nullptr;
      auto result = dict ? dict->GetDictionary("result") : nullptr;
      const bool ready = success && result && result->GetBool("value") && !dict->HasKey("exceptionDetails");
      if (!ready) {
        if (++readiness_attempts_ >= 20) {
          std::cout << "P0 extension_ready=0\nP0 load_error_code=" << last_load_error_ << std::endl;
          CloseProbe();
          return;
        }
        // Only the read-only readiness check is retried. Never replay a proxy operation.
        started_ = false;
        CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> target, std::string url) {
          if (target->IsValid()) target->GetMainFrame()->LoadURL(url);
        }, browser, extension_url_ + "options.html"), 250);
        return;
      }
      std::cout << "P0 extension_ready=1\nP0 options_document=1" << std::endl;
      if (storage_done_) {
        browser->GetHost()->StartDownload(origin_ + "/download");
        return;
      }
      // Verify the initial proxy state and select direct before the first fixture navigation.
      auto args = CefDictionaryValue::Create();
      args->SetString("expression", "(" + script_ + ")('" + origin_ + "')");
      args->SetBool("awaitPromise", true); args->SetBool("returnByValue", true);
      Send(browser, 2, "Runtime.evaluate", args);
      return;
    }
    if (id == 2) {
      // Only synthetic fixture results may leave the browser. Never dump arbitrary CDP payloads.
      auto parsed = CefParseJSON(CefString(static_cast<const char*>(data), size), JSON_PARSER_RFC);
      auto dictionary = parsed && parsed->GetType() == VTYPE_DICTIONARY ? parsed->GetDictionary() : nullptr;
      auto result = dictionary ? dictionary->GetDictionary("result") : nullptr;
      auto value = result ? result->GetDictionary("value") : nullptr;
      std::cout << "P0 evaluation_success=" << success << "\nP0 evaluation_exception=" << (dictionary && dictionary->HasKey("exceptionDetails")) << "\nP0 value_object=" << bool(value) << std::endl;
      for (const char* key : {"chromePresent", "runtimePresent", "proxyPresent"}) std::cout << "P0 " << key << "=" << (value && value->GetBool(key)) << std::endl;
      bool passed = success && value && !dictionary->HasKey("exceptionDetails");
      for (const char* key : {"extension", "worker", "direct", "http", "pac", "socks", "restore", "custom", "authentication", "profile_state", "tls", "cancellation"}) {
        const bool ok = value && value->GetBool(key);
        passed = passed && ok;
        std::cout << "P0 " << key << "=" << ok << std::endl;
      }
      exit_code = passed ? 0 : 1;
      if (passed) Send(browser, 30, "Extensions.getStorageItems", StorageArgs(true));
      else CloseProbe();
    }
    if (id >= 100) {
      auto parsed = CefParseJSON(CefString(static_cast<const char*>(data), size), JSON_PARSER_RFC);
      auto result = parsed && parsed->GetType() == VTYPE_DICTIONARY ? parsed->GetDictionary() : nullptr;
      const bool valid = success && result && result->GetString("body") == "starryfish-synthetic-direct";
      std::cout << "P0 response_body=" << valid << std::endl;
    }
  }
  void OnDevToolsEvent(CefRefPtr<CefBrowser> browser, const CefString& method,
      const void* data, size_t size) override {
    const auto event = method.ToString();
    if (event != "Network.responseReceived" && event != "Network.loadingFinished" &&
        event != "Network.requestWillBeSent" && event != "Network.loadingFailed") return;
    auto parsed = CefParseJSON(CefString(static_cast<const char*>(data), size), JSON_PARSER_RFC);
    if (!parsed || parsed->GetType() != VTYPE_DICTIONARY) return;
    auto params = parsed->GetDictionary();
    const auto request = params->GetString("requestId").ToString();
    if (event == "Network.requestWillBeSent") {
      auto item = params->GetDictionary("request");
      if (item && item->GetString("url") == origin_ + "/slow") canceled_request_ = request;
      if (item && item->GetString("url") == tls_origin_ + "/tls") tls_request_ = request;
      return;
    }
    if (event == "Network.loadingFailed") {
      if (request == canceled_request_) {
        std::cout << "P0 cancellation_event=" << params->GetBool("canceled") << std::endl;
        auto args = CefDictionaryValue::Create(); args->SetString("requestId", request);
        Send(browser, 20, "Network.getResponseBody", args);
        canceled_request_.clear();
      }
      if (request == tls_request_) {
        std::cout << "P0 tls_certificate_rejected=" <<
          (params->GetString("errorText").ToString().rfind("net::ERR_CERT_", 0) == 0) << std::endl;
        tls_request_.clear();
      }
      pending_.erase(request);
      return;
    }
    if (event == "Network.responseReceived") {
      auto response = params->GetDictionary("response");
      if (response && response->GetString("url") == origin_ + "/direct") pending_[request] = true;
    } else if (pending_.erase(request)) {
      auto args = CefDictionaryValue::Create(); args->SetString("requestId", request);
      Send(browser, 100, "Network.getResponseBody", args);
    }
  }
 private:
  std::string extension_url_, origin_, script_, tls_origin_, canceled_request_, tls_request_;
  bool started_ = false;
  bool storage_done_ = false, storage_boundary_ = false, storage_boundary_submitted_ = false;
  int readiness_attempts_ = 0, last_load_error_ = 0;
  int next_command_ = 0;
  const bool probe_;
  std::shared_ptr<starryfish::mac::PrivateDirectory> downloads_;
  bool download_complete_ = false, download_canceled_ = false;
  std::map<int, int> commands_;
  std::map<std::string, bool> pending_;
  CefRefPtr<CefRegistration> registration_;
  IMPLEMENT_REFCOUNTING(Client);
};
class App : public CefApp, public CefBrowserProcessHandler {
 public:
  App(std::string extension, std::string id, std::string origin, std::string script, std::string downloads)
      : extension_(std::move(extension)), id_(std::move(id)), origin_(std::move(origin)), script_(std::move(script)), downloads_(std::move(downloads)) {}
  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }
  CefRefPtr<CefClient> GetDefaultClient() override {
    return new Client("chrome-extension://" + id_ + "/", origin_, script_, downloads_, false);
  }
  void OnBeforeCommandLineProcessing(const CefString& process, CefRefPtr<CefCommandLine> command) override {
    if (!process.empty()) return;
    // Synthetic P0 roots only; never use the mock keychain for real profiles.
    command->AppendSwitch("use-mock-keychain");
    if (!cookie_bootstrap) command->AppendSwitchWithValue("load-extension", extension_);
    command->AppendSwitch("disable-background-networking");
    command->AppendSwitch("no-first-run");
    command->AppendSwitch("no-default-browser-check");
    command->AppendSwitch("disable-component-update");
    command->AppendSwitchWithValue("host-resolver-rules", "MAP fixture.starryfish.invalid 127.0.0.1, MAP child.fixture.invalid 127.0.0.1, MAP * ~NOTFOUND, EXCLUDE 127.0.0.1");
  }
  void OnContextInitialized() override {
    std::cout << "P0 context_initialized=1" << std::endl;
    if (cookie_bootstrap) {
      exit_code = 0;
      // This callback can run inside CefInitialize, before our message loop.
      CefPostTask(TID_UI, base::BindOnce([] { CefQuitMessageLoop(); }));
      return;
    }
    auto client = new Client("chrome-extension://" + id_ + "/", origin_, script_, downloads_);
    auto view = CefBrowserView::CreateBrowserView(client, "chrome-extension://" + id_ + "/options.html",
      CefBrowserSettings(), nullptr, CefRequestContext::GetGlobalContext(), new View);
    CefWindow::CreateTopLevelWindow(new Window(view));
    CefPostDelayedTask(TID_UI, base::BindOnce([] {
      if (!browsers.empty()) { std::cout << "P0 timeout=1" << std::endl; exit_code = 1; CloseProbe(); }
    }), 45000);
  }
 private:
  std::string extension_, id_, origin_, script_, downloads_;
  IMPLEMENT_REFCOUNTING(App);
};
}
CefRefPtr<CefApp> MakeProbe(const std::string& extension, const std::string& id, const std::string& phase,
    const std::string& origin, const std::string& script, const std::string& downloads) {
  resume_profile = phase == "resume";
  local_storage_restored = phase == "local-restored";
  cookie_storage_restored = phase == "cookie-restored";
  cookie_bootstrap = phase == "cookie-bootstrap";
  return new App(extension, id, origin, script, downloads);
}
void CloseProbe() {
  const auto closing = browsers;
  for (auto browser : closing) browser->GetHost()->CloseBrowser(true);
}
int ProbeExitCode() { return exit_code; }
