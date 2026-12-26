#pragma once
// Test-only, in-memory public-origin documents. No TLS connection or account.
#include "../../../app/checks/login_redirect_contract.h"
#include "include/cef_resource_handler.h"
#include <atomic>
#include <cstring>
namespace starryfish::mac {
inline constexpr char kLoginFixtureEntry[]="https://game.granbluefantasy.jp/#login";
inline std::atomic<int> login_fixture_starts{0},login_fixture_federated{0},login_fixture_bridges{0},login_fixture_callbacks{0};
inline std::atomic<int> login_fixture_close_delay{200};
class LoginFixtureResponse : public CefResourceHandler {
 public:
  LoginFixtureResponse(std::string body,std::string redirect={},std::string mime="text/html")
      :body_(std::move(body)),redirect_(std::move(redirect)),mime_(std::move(mime)){}
  bool Open(CefRefPtr<CefRequest>,bool& handle,CefRefPtr<CefCallback>)override{handle=true;return true;}
  void GetResponseHeaders(CefRefPtr<CefResponse> response,int64_t& length,CefString& target)override{
    response->SetStatus(redirect_.empty()?200:302);response->SetStatusText(redirect_.empty()?"OK":"Found");response->SetMimeType(mime_);
    CefResponse::HeaderMap headers={{"Cache-Control","no-store"}};if(!redirect_.empty())headers.emplace("Location",redirect_);
    response->SetHeaderMap(headers);target.clear();length=body_.size();
  }
  bool Read(void* output,int count,int& read,CefRefPtr<CefResourceReadCallback>)override{
    read=static_cast<int>(std::min(static_cast<size_t>(std::max(count,0)),body_.size()-position_));
    if(read)std::memcpy(output,body_.data()+position_,read);position_+=read;return read>0;
  }
  void Cancel()override{}
 private:
  std::string body_,redirect_,mime_;size_t position_=0;
  IMPLEMENT_REFCOUNTING(LoginFixtureResponse);
};
inline CefRefPtr<CefResourceHandler> LoginMainFixture(CefRefPtr<CefRequest> request){
  const auto url=request->GetURL().ToString();if(url.substr(0,url.find_first_of("?#"))!="https://game.granbluefantasy.jp/")return nullptr;
  return new LoginFixtureResponse(std::string(R"sf(<!doctype html><meta charset="utf-8"><title>Synthetic login fixture</title>
<p id="channel">ログインするアカウントを選択してください。</p>
<button id="login-button" style="position:fixed;left:100px;top:100px;width:80px;height:40px;z-index:2147483647">Synthetic login</button>
<script>
window.__sfSyntheticLoginOpener=sessionStorage.getItem('__sfSyntheticLoginOpener')==='yes';
addEventListener('message',event=>{if(event.origin==='https://connect.mobage.jp' && event.data==='synthetic-login-opener'){window.__sfSyntheticLoginOpener=true;sessionStorage.setItem('__sfSyntheticLoginOpener','yes');}});
addEventListener('message',event=>{if(event.origin==='https://connect.mobage.jp' && event.data?.kind==='synthetic-login-resources'){
  for(const key of ['style','image','script','widget'])sessionStorage.setItem('login-resource-'+key,String(event.data[key]===true));
}});
document.querySelector('#login-button').onclick=()=>window.open(window.__sfLoginTarget || ')sf")+gbrowser::checks::kLoginFixtureStart+R"sf(','starryfish-synthetic-login','popup,width=620,height=760');
</script>)sf");
}
inline CefRefPtr<CefResourceHandler> LoginPopupFixture(CefRefPtr<CefRequest> request){
  const auto url=request->GetURL().ToString();
  if(url==gbrowser::checks::kLoginFixtureStart){++login_fixture_starts;return new LoginFixtureResponse("",gbrowser::checks::kLoginFixtureFederated);}
  if(url==gbrowser::checks::kLoginFixtureFederated){++login_fixture_federated;return new LoginFixtureResponse("",gbrowser::checks::kLoginFixtureBridge);}
  if(url==gbrowser::checks::kLoginFixtureBridge){++login_fixture_bridges;return new LoginFixtureResponse("","https://connect.mobage.jp/federated/login/mobage/callback");}
  if(url=="https://connect.mobage.jp/federated/login/mobage/callback"){
    ++login_fixture_callbacks;return new LoginFixtureResponse("","https://connect.mobage.jp/login");
  }
  if(url=="https://connect.mobage.jp/login")
    return new LoginFixtureResponse(std::string(R"sf(<!doctype html><meta charset="utf-8"><title>Synthetic login form</title>
<link rel="stylesheet" href="https://cdn-widget.mobage.jp/static/css/pc/theme/grbl.min.css">
<script src="https://cdn-connect.mobage.jp/static/js/pc/build/connect.min.js"></script>
<img id="logo" src="https://cdn-widget.mobage.jp/static/img/common/icon_loading.gif">
<div id="widget"></div>
<script>
const widget=new Promise(resolve=>addEventListener('message',event=>{
  if(event.origin==='https://www.google.com' && event.source===document.querySelector('#widget iframe')?.contentWindow && event.data==='synthetic-widget-loaded')resolve(true);
}));
addEventListener('load',async()=>{
  const widgetReady=await Promise.race([widget,new Promise(resolve=>setTimeout(()=>resolve(false),1500))]);
  setTimeout(()=>{
  if(window.opener){
    const target='https://game.granbluefantasy.jp';
    window.opener.postMessage({kind:'synthetic-login-resources',style:getComputedStyle(document.body).getPropertyValue('--login-ready').trim()==='yes',
      image:document.querySelector('#logo').naturalWidth===1,script:window.loginScriptReady===true,widget:widgetReady},target);
    window.opener.postMessage('synthetic-login-opener',target);
  }
  window.close();
},)sf")+std::to_string(login_fixture_close_delay.load())+R"sf();});
</script><script src="https://www.google.com/recaptcha/api.js"></script>)sf");
  if(url=="https://cdn-widget.mobage.jp/static/css/pc/theme/grbl.min.css")
    return new LoginFixtureResponse("body{--login-ready:yes}","","text/css");
  if(url=="https://cdn-connect.mobage.jp/static/js/pc/build/connect.min.js")
    return new LoginFixtureResponse("window.loginScriptReady=true;","","text/javascript");
  if(url=="https://cdn-widget.mobage.jp/static/img/common/icon_loading.gif"){
    constexpr char pixel[]="GIF89a\x01\x00\x01\x00\x80\x00\x00\x00\x00\x00\xff\xff\xff,\x00\x00\x00\x00\x01\x00\x01\x00\x00\x02\x02\x44\x01\x00;";
    return new LoginFixtureResponse(std::string(pixel,sizeof(pixel)-1),"","image/gif");
  }
  if(url=="https://www.google.com/recaptcha/api.js")
    return new LoginFixtureResponse("const f=document.createElement('iframe');f.src='https://www.google.com/recaptcha/api2/anchor';document.querySelector('#widget').append(f);","","text/javascript");
  if(url=="https://www.google.com/recaptcha/api2/anchor")
    return new LoginFixtureResponse("<!doctype html><script src='https://www.gstatic.com/recaptcha/releases/fixture/widget.js'></script>");
  if(url=="https://www.gstatic.com/recaptcha/releases/fixture/widget.js")
    return new LoginFixtureResponse("parent.postMessage('synthetic-widget-loaded','https://connect.mobage.jp');","","text/javascript");
  return nullptr;
}
}
