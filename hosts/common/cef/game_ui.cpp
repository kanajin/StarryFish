#include "game_ui.h"
#include "embedded_scripts.h"
#include "include/cef_parser.h"
#include <chrono>
namespace starryfish::cef {
namespace {
uint64_t Now(){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
bool Source(const std::string& url){return url.rfind("https://game.granbluefantasy.jp/",0)==0;}
}
GameUi::GameUi(CefRefPtr<CefBrowser> browser,std::function<void(Geometry)> changed):browser_(browser),changed_(std::move(changed)) {
  registration_=browser_->GetHost()->AddDevToolsMessageObserver(this);
}
void GameUi::Reset(){pending_=0;sent_=0;stalled_=false;url_.clear();frame_.clear();if(changed_) changed_({});}
void GameUi::Detach(){changed_={};Reset();registration_=nullptr;browser_=nullptr;}
void GameUi::Poll(){
  if(!browser_ || stalled_) return;
  const auto frame=browser_->GetMainFrame();if(!frame || !Source(frame->GetURL())) return;
  const auto now=Now();
  // Do not queue more evaluation behind a hung renderer. Navigation resets it.
  if(pending_) {if(now-sent_>=2000) {pending_=0;stalled_=true;}return;}
  if(now-sent_<500) return;
  url_=frame->GetURL();frame_=frame->GetIdentifier();sent_=now;
  auto p=CefDictionaryValue::Create();p->SetBool("returnByValue",true);p->SetBool("awaitPromise",false);
  p->SetString("expression",std::string(kGameUiScript)+"()");
  pending_=browser_->GetHost()->ExecuteDevToolsMethod(0,"Runtime.evaluate",p);
}
void GameUi::OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser,int id,bool success,const void* data,size_t size){
  if(!pending_ || id!=pending_) return;
  pending_=0;
  if(!browser_ || !browser_->IsSame(browser) || !success || !data || size>2048) return;
  const auto frame=browser_->GetMainFrame();
  if(!frame || frame->GetIdentifier()!=frame_ || frame->GetURL()!=url_ || !Source(url_)) return;
  auto value=CefParseJSON(CefString(static_cast<const char*>(data),size),JSON_PARSER_RFC);
  if(!value || value->GetType()!=VTYPE_DICTIONARY) return;
  auto response=value->GetDictionary();if(response->HasKey("exceptionDetails")) return;
  auto result=response->GetDictionary("result");auto v=result?result->GetDictionary("value"):nullptr;
  if(!v || v->GetType("moba")!=VTYPE_INT || v->GetType("menu")!=VTYPE_INT || v->GetType("width")!=VTYPE_INT) return;
  Geometry g{v->GetInt("moba"),v->GetInt("menu"),v->GetInt("width")};
  if(g.moba<0 || g.moba>256 || g.menu<0 || g.menu>512 || g.width<1 || g.width>100000) return;
  if(changed_) changed_(g);
}
}
