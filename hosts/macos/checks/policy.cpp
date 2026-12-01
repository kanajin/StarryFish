#include "proxy_initialization.h"
#include "component_update.h"
#include "tarou_pane.h"
#include "../../../app/checks/helper_target_contract.h"
#include "../../../app/checks/helper_window_contract.h"
#include "../../../app/checks/login_resume_contract.h"
#include "../../../app/checks/login_redirect_contract.h"
#include "gbf_policy.h"
#include "../../../app/checks/bookmark_contract.h"
#include <cstdlib>
#include <iostream>
using namespace gbrowser;
void Check(bool ok) { if (!ok) { std::cerr << "policy check failed\n"; std::abort(); } }
int main() {
  gbrowser::checks::BookmarkContract();
  gbrowser::checks::HelperTargetContract();
  gbrowser::checks::HelperWindowContract();
  gbrowser::checks::LoginResumeContract();
  gbrowser::checks::LoginRedirectContract();
  Check(IsGbfLoginPopup(RunMode::Gbf, GbfHomeUrl(), "https://connect.mobage.jp/login", true));
  for (const auto& url : {"http://connect.mobage.jp/login", "https://connect.mobage.jp.evil.invalid/login",
       "https://evil.invalid@connect.mobage.jp/login", "https://connect.mobage.jp:8443/login", "file:///tmp/login"})
    Check(!IsGbfLoginPopup(RunMode::Gbf, GbfHomeUrl(), url, true));
  Check(!IsGbfLoginPopup(RunMode::Gbf, "https://evil.invalid/", "https://connect.mobage.jp/login", true));
  Check(!IsGbfLoginPopup(RunMode::Gbf, GbfHomeUrl(), "https://connect.mobage.jp/login", false));
  Check(!IsGbfResourceUrl("https://game.granbluefantasy.jp/rest/raid/test.json", "POST", "null", false, false));
  Check(IsGbfResourceUrl("https://game.granbluefantasy.jp/rest/raid/test.json", "POST", "https://game.granbluefantasy.jp", false, false));
  const std::string login_origin="https://connect.mobage.jp", theme_host="https://cdn-widget.mobage.jp";
  const std::string theme=theme_host+"/static/css/pc/theme/grbl.min.css";
  for(const auto& path:{"/static/css/pc/theme/grbl.min.css","/static/img/pc/theme/grbl/bg.jpg",
      "/static/img/common/icon_loading.gif","/static/img/pc/common/select_btn.gif","/static/img/pc/sprite/base-s14a9e106eb.png"}) {
    Check(IsGbfResourceUrl(theme_host+path,"GET",login_origin,false,false));
    Check(IsGbfResourceUrl(theme_host+path,"HEAD",login_origin,false,false));
  }
  Check(!IsGbfResourceUrl(theme,"GET","https://example.org",false,false));
  Check(!IsGbfResourceUrl(theme,"POST",login_origin,false,false));
  Check(!IsGbfResourceUrl(theme,"GET",login_origin,true,false));
  Check(!IsGbfResourceUrl(theme,"GET",login_origin,false,true));
  Check(!IsGbfResourceUrl(theme_host+"/static/unrelated.js","GET",login_origin,false,false));
  Check(!IsGbfResourceUrl(theme_host+"/static/img/pc/sprite/base-s14a9e106eb.js","GET",login_origin,false,false));
  GbfFrameScope scope; scope.count = 2; scope.complete = scope.subframe = true;
  scope.urls[0] = "about:blank"; scope.urls[1] = GbfHomeUrl();
  Check(!IsGbfCaptchaFrameNavigation("https://www.google.com/recaptcha/api2/anchor", scope));
  scope.urls[1] = "https://connect.mobage.jp/login";
  Check(IsGbfCaptchaFrameNavigation("https://www.google.com/recaptcha/api2/anchor", scope));
  const std::string anchor="https://www.google.com/recaptcha/api2/anchor";
  scope.urls[0].clear();
  Check(IsGbfCaptchaFrameNavigation(anchor,scope));
  Check(IsGbfCaptchaRequest(anchor,"GET","null",true,false,scope));
  Check(!IsGbfCaptchaRequest(anchor,"GET","null",false,false,scope));
  Check(!IsGbfCaptchaRequest(anchor,"POST","null",true,false,scope));
  Check(!IsGbfCaptchaRequest(anchor,"GET","null",true,true,scope));
  Check(!IsGbfCaptchaRequest("https://www.google.com/recaptcha/api2/reload","GET","null",true,false,scope));
  scope.complete=false;
  Check(!IsGbfCaptchaRequest(anchor,"GET","null",true,false,scope));
  scope.complete=true;
  scope.urls[0]=anchor;
  Check(!IsGbfCaptchaRequest(anchor,"GET","null",true,false,scope));
  const std::string badge_logo="https://www.gstatic.com/recaptcha/api2/logo_48.png";
  const std::string google_origin="https://www.google.com";
  for(const auto* method:{"GET","HEAD"})
    Check(IsGbfCaptchaRequest(badge_logo,method,google_origin,false,false,scope));
  Check(!IsGbfCaptchaRequest(badge_logo,"POST",google_origin,false,false,scope));
  Check(!IsGbfCaptchaRequest(badge_logo,"GET",google_origin,true,false,scope));
  Check(!IsGbfCaptchaRequest(badge_logo,"GET",google_origin,false,true,scope));
  Check(!IsGbfCaptchaRequest(badge_logo,"GET",login_origin,false,false,scope));
  Check(!IsGbfCaptchaRequest(badge_logo+"?other","GET",google_origin,false,false,scope));
  Check(!IsGbfCaptchaRequest("https://www.gstatic.com/recaptcha/api2/other.png","GET",google_origin,false,false,scope));
  scope.urls[0]=scope.urls[1];
  Check(!IsGbfCaptchaRequest(badge_logo,"GET",login_origin,false,false,scope));
  scope.urls[0].clear();
  scope.urls[1] = "https://evil.invalid/";
  Check(!IsGbfCaptchaFrameNavigation("https://www.google.com/recaptcha/api2/anchor", scope));
  Check(!IsGbfCaptchaRequest(anchor,"GET","null",true,false,scope));
  ProxyInitialization p(1, 2, 3, "frame", "synthetic-a", 100, ProxyAction::Direct);
  Check(p.Query("1:begin", 2, 3, "frame", "synthetic-b", 101) == ProxyInitializationReply::Reject);
  Check(p.Query("1:begin", 2, 3, "frame", "synthetic-a", 101) == ProxyInitializationReply::Authorize);
  Check(p.Query("1:apply", 2, 3, "frame", "synthetic-a", 102) == ProxyInitializationReply::Authorize);
  Check(p.Expire(60100));
  Check(p.state() == ProxyInitializationState::Unconfirmed);
  Check(p.Query("1:matched", 2, 3, "frame", "synthetic-a", 60101) == ProxyInitializationReply::Reject);
  ProxySelection s(ProxyAction::Direct, 1, 2, "frame", "synthetic-a", 1, 100);
  s.BindController(3, true);
  Check(!s.Navigation(3));
  Check(s.Navigation(1));
  Check(!s.ConsumeReady(3, 101));
  TarouPaneBinding t;
  t.Begin(1, 2); t.PageFailed(1); t.Retry();
  Check(!t.MayCreate(2) && t.NeedsRetire(2));
  t.Closed(1); Check(t.MayCreate(2));
  Check(IsTarouGamePage("https://game.granbluefantasy.jp/"));
  Check(!IsTarouGamePage("https://game.granbluefantasy.jp.evil.invalid/"));
  ComponentUpdateRequest r{1, UpdateComponent::Tarou, 1,
    {std::string(32, 'a'), std::string(64, 'a'), "1"},
    {std::string(32, 'b'), std::string(64, 'b'), "2"}};
  ComponentUpdate u(r);
  auto first = *u.command();
  Check(u.Reply(first, UpdateReply::Confirmed));
  Check(!u.Reply(first, UpdateReply::Confirmed));
  Check(u.Reply(*u.command(), UpdateReply::Unknown));
  Check(u.outcome() == UpdateOutcome::Quarantined && !u.command());
  std::cout << "PASS shared policy: context binding, timeout, stale replies, quarantine, singleton\n";
}
