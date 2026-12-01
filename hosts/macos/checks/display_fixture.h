#pragma once
// Only included by STARRYFISH_SHELL_SMOKE. No real game or TLS connection is
// used: CEF serves this fixed document in memory to exercise real origin checks.
#include "include/wrapper/cef_stream_resource_handler.h"
#include <string>
#include <atomic>
#include <ctime>
#include "include/cef_request.h"
namespace starryfish::mac {
inline constexpr char kDisplayFixtureUrl[]="https://game.granbluefantasy.jp/#starryfish-display-fixture";
inline constexpr char kCooldownMainUrl[]="https://game.granbluefantasy.jp/#raid_multi/synthetic-main";
inline constexpr char kCooldownSecondaryUrl[]="https://game.granbluefantasy.jp/#raid_multi/synthetic-secondary";
inline constexpr char kCooldownNextUrl[]="https://game.granbluefantasy.jp/#raid_multi/synthetic-next";
inline std::atomic<int> cooldown_fixture_requests{0};
inline constexpr char kCachePublicUrl[]="https://prd-game-a-granbluefantasy.akamaized.net/assets/starryfish-synthetic.js?v=1";
inline constexpr char kCacheCookieUrl[]="https://game.granbluefantasy.jp/assets/starryfish-synthetic.js?v=1";
inline constexpr char kCachePrivateUrl[]="https://prd-game-a-granbluefantasy.akamaized.net/assets/starryfish-private.js?v=1";
inline std::atomic<int> cache_public_requests{0},cache_cookie_requests{0},cache_private_requests{0},cache_cookie_seen{0};
inline bool DisplayFixtureUrl(const std::string& value) {
  if(value==kCachePublicUrl || value==kCacheCookieUrl || value==kCachePrivateUrl) return true;
  const auto url=value.substr(0,value.find('?'));
  return url.substr(0,url.find('#'))=="https://game.granbluefantasy.jp/" ||
      url=="https://game.granbluefantasy.jp/rest/raid/start.json" || url=="https://game.granbluefantasy.jp/rest/raid/ability_result.json";
}
inline CefRefPtr<CefResourceHandler> DisplayFixture(const std::string& url) {
  if(!DisplayFixtureUrl(url)) return nullptr;
  if(url==kCachePublicUrl || url==kCacheCookieUrl || url==kCachePrivateUrl) {
    if(url==kCachePublicUrl) ++cache_public_requests;else if(url==kCacheCookieUrl) ++cache_cookie_requests;else ++cache_private_requests;
    static const std::string body="document.currentScript.dataset.executed='1';/*"+std::string(256*1024,'x')+"*/";
    const auto now=std::time(nullptr);std::tm utc{};gmtime_r(&now,&utc);char date[64];std::strftime(date,sizeof(date),"%a, %d %b %Y %H:%M:%S GMT",&utc);
    return new CefStreamResourceHandler(200,"OK","text/javascript",{{"Content-Type","text/javascript"},{"Content-Length",std::to_string(body.size())},
        {"Date",date},{"Cache-Control",url==kCachePrivateUrl?"private, max-age=3600":"public, max-age=3600"},{"Access-Control-Allow-Origin","*"}},
        CefStreamReader::CreateForData(const_cast<char*>(body.data()),body.size()));
  }
  if(url.find("/rest/raid/")!=url.npos) {
    static constexpr char main[]=R"({"token":"synthetic-secret","ability":{"a":{"pos":0,"list":{"1":[{"ability-recast":3}],"2":[{"ability-recast":0}]}},"b":{"pos":1,"list":{"1":[{"ability-recast":7}]}}}})";
    static constexpr char secondary[]=R"({"ability":{"a":{"pos":0,"list":{"1":[{"ability-recast":9}]}}}})";
    const bool primary=url.find("/start.json")!=url.npos;++cooldown_fixture_requests;
    return new CefStreamResourceHandler(200,"OK","application/json",{{"Cache-Control","no-store"},{"Set-Cookie","synthetic=synthetic-secret; Secure; HttpOnly"}},
        CefStreamReader::CreateForData(const_cast<char*>(primary?main:secondary),primary?sizeof(main)-1:sizeof(secondary)-1));
  }
  static constexpr char html[]=R"sfhtml(<!doctype html><meta charset="utf-8"><title>Synthetic display fixture</title>
<style>#ready,#loading{width:300px;height:40px;pointer-events:auto}#img-loading,.img-loading-chara,.img-load{display:block;width:30px;height:20px;background:red}</style>
<div id="mobage-game-container"><div id="ready"><div id="img-loading"></div><div class="img-loading-chara"></div></div><div id="loading"><div class="img-load"></div></div></div>
<script>window.deviceRatio=1;</script><div id="submenu">synthetic menu</div>
)sfhtml";
  return new CefStreamResourceHandler(200,"OK","text/html",{{"Cache-Control","no-store"}},
      CefStreamReader::CreateForData(const_cast<char*>(html),sizeof(html)-1));
}
inline CefRefPtr<CefResourceHandler> DisplayRequestFixture(CefRefPtr<CefRequest> request) {
  if(request->GetURL()==kCacheCookieUrl) {
    CefRequest::HeaderMap headers;request->GetHeaderMap(headers);
    for(const auto& [name,value]:headers) if((name=="Cookie" || name=="cookie") && value.ToString().find("synthetic_cache=1")!=std::string::npos) ++cache_cookie_seen;
  }
  return DisplayFixture(request->GetURL());
}
inline std::string DisplayAppearance(bool hidden,bool secondary) {
  return std::string("['#img-loading','.img-loading-chara','.img-load'].every(s=>getComputedStyle(document.querySelector(s)).opacity==='")+
      (hidden?"0":"1")+"') && ['#ready','#loading'].every(s=>{const e=document.querySelector(s),c=getComputedStyle(e);return c.opacity==='1' && c.pointerEvents==='auto' && e.getBoundingClientRect().width===300}) && "+
      (secondary?"['#gbf-bookmark-lacia','#show-setting-bookmark','#gbf-bookmark-setting'].every(s=>getComputedStyle(document.querySelector(s)).display==='none')":
       "getComputedStyle(document.querySelector('#gbf-bookmark-lacia')).display==='flex' && getComputedStyle(document.querySelector('#show-setting-bookmark')).display==='block' && getComputedStyle(document.querySelector('#gbf-bookmark-setting')).display==='none'")+
      " && document.querySelectorAll('#gbf-bookmark-lacia').length===1 && getComputedStyle(document.querySelector('#submenu')).visibility==='"+(secondary?"hidden'":"visible'");
}
}
