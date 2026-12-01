#include "helper_document.h"
#include "include/cef_parser.h"
#include <stdexcept>
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
namespace starryfish::mac {
namespace {
std::string Quote(const std::string& text){auto value=CefValue::Create();value->SetString(text);return CefWriteJSON(value,JSON_WRITER_DEFAULT).ToString();}
}
HelperDocument::HelperDocument(CefRefPtr<CefBrowser> browser,std::string url):browser_(browser),url_(std::move(url)) {
  CEF_REQUIRE_UI_THREAD();
  const auto slash=url_.find('/',19);
  if(url_.rfind("chrome-extension://",0)!=0 || slash==url_.npos || slash!=51)throw std::runtime_error("helper document unavailable");
  origin_=url_.substr(0,slash);
  registration_=browser_->GetHost()->AddDevToolsMessageObserver(this);
}
bool HelperDocument::Current() const {
  if(!browser_)return false;
  const auto frame=browser_->GetMainFrame();if(!frame || frame->GetIdentifier()!=frame_)return false;
  const auto url=frame->GetURL().ToString();return url.substr(0,url.find('#'))==url_;
}
void HelperDocument::Navigation(){++epoch_;pending_=0;object_.clear();frame_.clear();body_.clear();reply_={};binding_=false;}
void HelperDocument::Detach(){Navigation();registration_=nullptr;browser_=nullptr;}
bool HelperDocument::Call(std::string body,Reply reply) {
  CEF_REQUIRE_UI_THREAD();
  if(!browser_ || reply_ || !reply || body.empty() || body.size()>65536)return false;
  auto frame=browser_->GetMainFrame();if(!frame)return false;
  const auto url=frame->GetURL().ToString();if(url.substr(0,url.find('#'))!=url_)return false;
  if(frame->GetIdentifier()!=frame_) {object_.clear();frame_=frame->GetIdentifier();}
  body_=std::move(body);reply_=std::move(reply);const auto epoch=++epoch_;
  if(object_.empty()) {
    binding_=true;
    auto parameters=CefDictionaryValue::Create();parameters->SetBool("returnByValue",false);
    parameters->SetString("expression","(()=>{if(location.href.split('#')[0]!=="+Quote(url_)+" || !globalThis.chrome?.runtime || 'chrome-extension://'+chrome.runtime.id!=="+Quote(origin_)+")return null;return document;})()");
    pending_=browser_->GetHost()->ExecuteDevToolsMethod(0,"Runtime.evaluate",parameters);
  }else Run();
  if(!pending_) {Finish(false);return true;}
  CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<HelperDocument> self,uint64_t epoch){if(self->epoch_==epoch && self->reply_)self->Finish(false);},CefRefPtr<HelperDocument>(this),epoch),8000);
  return true;
}
void HelperDocument::Run() {
  binding_=false;
  if(!Current() || object_.empty()){Finish(false);return;}
  auto parameters=CefDictionaryValue::Create();parameters->SetString("objectId",object_);
  parameters->SetString("functionDeclaration","function(){if(this!==document || location.href.split('#')[0]!=="+Quote(url_)+" || !globalThis.chrome?.runtime || 'chrome-extension://'+chrome.runtime.id!=="+Quote(origin_)+")throw new Error('helper document changed');return (async()=>{"+body_+"})();}");
  parameters->SetBool("returnByValue",true);parameters->SetBool("awaitPromise",true);
  pending_=browser_->GetHost()->ExecuteDevToolsMethod(0,"Runtime.callFunctionOn",parameters);
}
void HelperDocument::Finish(bool success,const std::string& value) {
  pending_=0;body_.clear();binding_=false;
  if(!success)object_.clear();
  auto reply=std::move(reply_);reply_={};if(reply)reply(success,value);
}
void HelperDocument::OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser,int id,bool success,const void* data,size_t size) {
  if(!pending_ || pending_!=id || !reply_)return;
  pending_=0;
  if(!browser_ || browser->GetIdentifier()!=browser_->GetIdentifier() || !success || !Current() || !data || size>8192){Finish(false);return;}
  auto parsed=CefParseJSON(CefString(static_cast<const char*>(data),size),JSON_PARSER_RFC);
  auto args=parsed && parsed->GetType()==VTYPE_DICTIONARY?parsed->GetDictionary():nullptr;
  auto result=args && !args->HasKey("exceptionDetails")?args->GetDictionary("result"):nullptr;
  if(!result){Finish(false);return;}
  if(binding_) {
    object_=result->GetString("objectId").ToString();
    if(object_.empty() || object_.size()>1024 || result->GetString("subtype")!="node"){Finish(false);return;}
    Run();if(!pending_ && reply_)Finish(false);return;
  }
  if(result->GetString("type")!="string" || result->GetType("value")!=VTYPE_STRING){Finish(false);return;}
  const auto value=result->GetString("value").ToString();if(value.size()>256){Finish(false);return;}
  Finish(true,value);
}
}
