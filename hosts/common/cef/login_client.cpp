#include "login_client.h"
#include "gbf_policy.h"
#include "embedded_scripts.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/cef_resource_handler.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include <atomic>
#include <mutex>
#ifdef STARRYFISH_SHELL_SMOKE
#include "login_fixture.h"
#include <iostream>
#endif
namespace starryfish::cef {
namespace {
gbrowser::GbfFrameScope FrameScope(CefRefPtr<CefFrame> frame){
  gbrowser::GbfFrameScope scope;scope.subframe=frame && !frame->IsMain();
  while(frame && frame->IsValid() && scope.count<scope.urls.size()){
    scope.urls[scope.count++]=frame->GetURL();if(frame->IsMain()){scope.complete=true;break;}frame=frame->GetParent();
  }return scope;
}
}
struct LoginAccess {
  LoginAccess(const std::string& source,const std::string& initial):redirect(source,initial){}
  std::atomic<bool> active{false};std::mutex mutex;gbrowser::LoginRedirect redirect;
#ifdef STARRYFISH_SHELL_SMOKE
  bool synthetic=false;
#endif
  void RevokeRedirect(){std::lock_guard held(mutex);redirect={};}
  bool Allows(CefRefPtr<CefFrame> frame,CefRefPtr<CefRequest> request,bool navigation,bool download,const std::string& initiator){
    if(!active || !frame || !frame->IsValid() || download)return false;
    const auto url=request->GetURL().ToString(),method=request->GetMethod().ToString();
    if(gbrowser::IsGbfLoginBridgeUrl(url)){std::lock_guard held(mutex);return redirect.Allows(url,method,navigation,frame->IsMain(),download);}
    const auto scope=FrameScope(frame);
    if(gbrowser::IsGbfLoginSupportUrl(url))return gbrowser::IsGbfLoginSupportRequest(url,method,initiator,navigation,download,scope);
    return gbrowser::IsGbfResourceUrl(url,method,initiator,navigation,download) || gbrowser::IsGbfCaptchaRequest(url,method,initiator,navigation,download,scope);
  }
};
namespace {
class LoginRequests : public CefResourceRequestHandler {
 public:
  LoginRequests(std::shared_ptr<LoginAccess> access,bool navigation,bool download,std::string initiator):access_(std::move(access)),navigation_(navigation),download_(download),initiator_(std::move(initiator)){}
  cef_return_value_t OnBeforeResourceLoad(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame> frame,CefRefPtr<CefRequest> request,CefRefPtr<CefCallback>)override{
    const bool allowed=access_->Allows(frame,request,navigation_,download_,initiator_);
    return allowed?RV_CONTINUE:RV_CANCEL;
  }
  void OnResourceRedirect(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame> frame,CefRefPtr<CefRequest> request,CefRefPtr<CefResponse> response,CefString& target)override{
    if(!access_->active || !frame || !frame->IsValid())return;
    const auto source=request->GetURL().ToString();std::lock_guard held(access_->mutex);
    if(access_->redirect.Completed(source))access_->redirect={};
    if(gbrowser::IsGbfLoginBridgeUrl(target))access_->redirect.Begin(source,target,request->GetMethod(),response->GetStatus(),navigation_,frame->IsMain(),download_);
  }
  void OnResourceLoadComplete(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,CefRefPtr<CefRequest> request,CefRefPtr<CefResponse>,URLRequestStatus,int64_t)override{
    std::lock_guard held(access_->mutex);if(access_->redirect.Completed(request->GetURL()))access_->redirect={};
  }
  void OnProtocolExecution(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,CefRefPtr<CefRequest>,bool& allow)override{allow=false;}
#ifdef STARRYFISH_SHELL_SMOKE
  CefRefPtr<CefResourceHandler> GetResourceHandler(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,CefRefPtr<CefRequest> request)override{return access_->synthetic?starryfish::mac::LoginPopupFixture(request):nullptr;}
#endif
 private:
  std::shared_ptr<LoginAccess> access_;bool navigation_,download_;std::string initiator_;
  IMPLEMENT_REFCOUNTING(LoginRequests);
};
}
LoginClient::LoginClient(CefRefPtr<CefBrowser> source,std::string initial,LoginCallbacks callbacks):source_(source),source_frame_(source->GetMainFrame()->GetIdentifier()),source_url_(source->GetMainFrame()->GetURL()),access_(std::make_shared<LoginAccess>(source_url_,initial)),callbacks_(std::move(callbacks)){
#ifdef STARRYFISH_SHELL_SMOKE
  access_->synthetic=callbacks_.synthetic;
#endif
}
void LoginClient::Invalidate(){CEF_REQUIRE_UI_THREAD();live_=false;access_->active=false;access_->RevokeRedirect();}
void LoginClient::SourceNavigation(){CEF_REQUIRE_UI_THREAD();access_->RevokeRedirect();}
void LoginClient::OnAfterCreated(CefRefPtr<CefBrowser> browser){
  CEF_REQUIRE_UI_THREAD();browser_=browser;
  const auto frame=source_->GetMainFrame();
  const bool valid=live_ && callbacks_.source_current && callbacks_.source_current() && frame && frame->IsValid() && frame->GetIdentifier()==source_frame_ && frame->GetURL()==source_url_ &&
      browser->IsPopup() && browser->GetHost()->GetOpenerIdentifier()==source_->GetIdentifier() && browser->GetHost()->GetRequestContext()->IsSharingWith(source_->GetHost()->GetRequestContext());
#ifdef STARRYFISH_SHELL_SMOKE
  if(access_->synthetic)std::cout<<"LOGIN diagnostic_native="<<browser->IsPopup()<<","<<(browser->GetHost()->GetOpenerIdentifier()==source_->GetIdentifier())<<","<<browser->GetHost()->GetRequestContext()->IsSharingWith(source_->GetHost()->GetRequestContext())<<","<<valid<<std::endl;
#endif
  access_->active=valid;if(callbacks_.created)callbacks_.created(browser,valid);if(!valid)browser->GetHost()->CloseBrowser(true);
}
void LoginClient::OnBeforeClose(CefRefPtr<CefBrowser> browser){
  CEF_REQUIRE_UI_THREAD();const bool resume=access_->active.exchange(false) && resume_;access_->RevokeRedirect();
  if(callbacks_.closed)callbacks_.closed(browser,resume);
  browser_=nullptr;source_=nullptr;callbacks_={};
}
bool LoginClient::OnBeforeBrowse(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame> frame,CefRefPtr<CefRequest> request,bool,bool redirected){
  if(!access_->active)return true;
  const auto url=request->GetURL().ToString();
  if(frame->IsMain()){
    std::lock_guard held(access_->mutex);
    if(!access_->redirect.Navigation(url,redirected))access_->redirect={};
    if(gbrowser::IsGbfLoginBridgeUrl(url))return !access_->redirect.Allows(url,request->GetMethod(),true,true,false);
    return !(gbrowser::IsGbfPageUrl(url) || (url=="about:blank" && frame->GetURL().empty()));
  }
  const auto scope=FrameScope(frame);
  return !(url=="about:blank" || gbrowser::IsGbfPageUrl(url) || gbrowser::IsGbfCaptchaFrameNavigation(url,scope) || gbrowser::IsGbfLoginSupportFrameNavigation(url,scope));
}
CefRefPtr<CefResourceRequestHandler> LoginClient::GetResourceRequestHandler(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,CefRefPtr<CefRequest>,bool navigation,bool download,const CefString& initiator,bool& disable){
  disable=false;return new LoginRequests(access_,navigation,download,initiator);
}
bool LoginClient::OnBeforeUnloadDialog(CefRefPtr<CefBrowser>,const CefString&,bool reload,CefRefPtr<CefJSDialogCallback> callback){return callbacks_.before_unload?callbacks_.before_unload(reload,callback):false;}
void LoginClient::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,TerminationStatus,int,const CefString&){resume_=false;Invalidate();browser->GetHost()->CloseBrowser(true);}

LoginChannelProbe::LoginChannelProbe(CefRefPtr<CefBrowser> browser,std::function<bool()> current,std::function<void(bool)> reply):browser_(browser),frame_(browser->GetMainFrame()->GetIdentifier()),url_(browser->GetMainFrame()->GetURL()),current_(std::move(current)),reply_(std::move(reply)){}
CefRefPtr<LoginChannelProbe> LoginChannelProbe::Start(CefRefPtr<CefBrowser> browser,std::function<bool()> current,std::function<void(bool)> reply){
  CEF_REQUIRE_UI_THREAD();CefRefPtr<LoginChannelProbe> probe=new LoginChannelProbe(browser,std::move(current),std::move(reply));
  CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<LoginChannelProbe> self){self->Begin();},probe));
  CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<LoginChannelProbe> self){self->Finish(false);},probe),2000);return probe;
}
void LoginChannelProbe::Begin(){
  if(complete_ || !browser_ || !current_())return Finish(false);
  registration_=browser_->GetHost()->AddDevToolsMessageObserver(this);auto args=CefDictionaryValue::Create();
  args->SetString("expression",kLoginChannelVisibleScript);args->SetBool("returnByValue",true);
  pending_=browser_->GetHost()->ExecuteDevToolsMethod(0,"Runtime.evaluate",args);if(!pending_)Finish(false);
}
void LoginChannelProbe::OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser,int id,bool success,const void* data,size_t size){
  if(complete_ || !browser_ || !browser_->IsSame(browser))return;
  const bool bounded=success && data && size<=4096;auto bytes=bounded?std::string(static_cast<const char*>(data),size):std::string();
  CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<LoginChannelProbe> self,int id,bool success,std::string bytes){self->Result(id,success,bytes);},CefRefPtr<LoginChannelProbe>(this),id,bounded,std::move(bytes)));
}
void LoginChannelProbe::Result(int id,bool success,const std::string& bytes){
  if(complete_ || !pending_ || id!=pending_)return;
  const auto frame=browser_?browser_->GetMainFrame():nullptr;
  if(!success || !frame || !frame->IsValid() || frame->GetIdentifier()!=frame_ || frame->GetURL()!=url_ || !current_())return Finish(false);
  auto parsed=CefParseJSON(bytes,JSON_PARSER_RFC);auto response=parsed && parsed->GetType()==VTYPE_DICTIONARY?parsed->GetDictionary():nullptr;
  auto result=response?response->GetDictionary("result"):nullptr;
  Finish(response && !response->HasKey("exceptionDetails") && result && result->GetType("value")==VTYPE_BOOL && result->GetBool("value"));
}
void LoginChannelProbe::Finish(bool visible){
  if(complete_)return;
  complete_=true;pending_=0;registration_=nullptr;browser_=nullptr;current_={};
  auto reply=std::move(reply_);reply_={};if(reply)reply(visible);
}
void LoginChannelProbe::Cancel(){complete_=true;pending_=0;registration_=nullptr;browser_=nullptr;current_={};reply_={};}
void LoginChannelProbe::OnDevToolsAgentDetached(CefRefPtr<CefBrowser>){CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<LoginChannelProbe> self){self->Finish(false);},CefRefPtr<LoginChannelProbe>(this)));}
}
