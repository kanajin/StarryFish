#include "browser_identity.h"
#include "include/cef_parser.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include <algorithm>
namespace starryfish::mac {
namespace {
std::string Identifier(CefRefPtr<CefDictionaryValue> object,const char* key){
  if(object->GetType(key)!=VTYPE_STRING)return {};
  const auto value=object->GetString(key).ToString();
  return value.size()<=128 && std::all_of(value.begin(),value.end(),[](unsigned char c){return c>=0x21 && c<=0x7e;})?value:std::string();
}
}
BrowserIdentityQuery::BrowserIdentityQuery(CefRefPtr<CefBrowser> browser,Reply reply):browser_(browser),reply_(std::move(reply)){}
CefRefPtr<BrowserIdentityQuery> BrowserIdentityQuery::Start(CefRefPtr<CefBrowser> browser,Reply reply){
  CEF_REQUIRE_UI_THREAD();
  CefRefPtr<BrowserIdentityQuery> query=new BrowserIdentityQuery(browser,std::move(reply));
  CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<BrowserIdentityQuery> self){self->Begin();},query));
  CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<BrowserIdentityQuery> self){self->Finish(false);},query),5000);
  return query;
}
void BrowserIdentityQuery::Begin(){
  if(complete_ || !browser_)return;
  registration_=browser_->GetHost()->AddDevToolsMessageObserver(this);
  target_pending_=browser_->GetHost()->ExecuteDevToolsMethod(0,"Target.getTargetInfo",CefDictionaryValue::Create());
  frame_pending_=browser_->GetHost()->ExecuteDevToolsMethod(0,"Page.getFrameTree",CefDictionaryValue::Create());
  if(!target_pending_ && !frame_pending_)Finish(false);
}
void BrowserIdentityQuery::OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser,int id,bool success,const void* data,size_t size){
  if(complete_ || !browser_ || !browser_->IsSame(browser))return;
  const bool bounded=success && data && size<=16384;
  auto bytes=bounded?std::string(static_cast<const char*>(data),size):std::string();
  // Browser-side commands may answer inside ExecuteDevToolsMethod, before its
  // assigned ID is returned. Process after both IDs have been registered.
  CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<BrowserIdentityQuery> self,int id,bool success,std::string bytes){self->Result(id,success,bytes);},CefRefPtr<BrowserIdentityQuery>(this),id,bounded,std::move(bytes)));
}
void BrowserIdentityQuery::Result(int id,bool success,const std::string& bytes){
  if(complete_ || (id!=target_pending_ && id!=frame_pending_))return;
  const bool target=id==target_pending_;if(target)target_pending_=0;else frame_pending_=0;
  auto parsed=success?CefParseJSON(bytes,JSON_PARSER_RFC):nullptr;
  auto args=parsed && parsed->GetType()==VTYPE_DICTIONARY?parsed->GetDictionary():nullptr;
  if(args){
    if(target){auto info=args->GetDictionary("targetInfo");if(info && info->GetString("type")=="page"){
      identity_.target=Identifier(info,"targetId");identity_.opener=Identifier(info,"openerId");identity_.opener_frame=Identifier(info,"openerFrameId");}}
    else{auto tree=args->GetDictionary("frameTree");auto frame=tree?tree->GetDictionary("frame"):nullptr;if(frame)identity_.frame=Identifier(frame,"id");}
  }
  if(!target_pending_ && !frame_pending_)Finish(!identity_.target.empty() && !identity_.frame.empty());
}
void BrowserIdentityQuery::Finish(bool valid){
  if(complete_)return;
  complete_=true;target_pending_=frame_pending_=0;registration_=nullptr;browser_=nullptr;
  auto reply=std::move(reply_);reply_={};if(reply)reply(valid?std::optional<BrowserIdentity>(identity_):std::nullopt);
}
void BrowserIdentityQuery::OnDevToolsAgentDetached(CefRefPtr<CefBrowser>){
  CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<BrowserIdentityQuery> self){self->Finish(false);},CefRefPtr<BrowserIdentityQuery>(this)));
}
void BrowserIdentityQuery::Cancel(){complete_=true;reply_={};target_pending_=frame_pending_=0;registration_=nullptr;browser_=nullptr;}
}
