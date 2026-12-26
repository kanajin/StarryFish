#pragma once
#include "static_cache_policy.h"
namespace gbrowser::cache {
template<class Admitter, class RequireCheck> Entry RunContract(uint64_t now, const std::string& date_ascii, Admitter admit, RequireCheck Require) {
  const std::string url = "https://prd-game-a-granbluefantasy.akamaized.net/assets_en/img/sp/test.png?v=123";
  Request request{url, "GET", {}};
  Headers headers{{"Content-Type", "image/png"}, {"Cache-Control", "public, max-age=3600"}, {"Date", date_ascii},
      {"Content-Length", "4"}, {"Access-Control-Allow-Origin", "*"}, {"Cross-Origin-Resource-Policy", "cross-origin"}, {"X-Content-Type-Options", "nosniff"}};
  Require(GameDocument("https://game.granbluefantasy.jp/#mypage") && GameDocument("https://gbf.game.mbga.jp/#mypage") &&
      !GameDocument("https://connect.mobage.jp/") && !GameDocument("https://game.granbluefantasy.jp.evil/"), "cache document scope mismatch");
  Require(Eligible(request), "valid static resource rejected");
  for (const auto* bad : {"http://prd-game-a-granbluefantasy.akamaized.net/assets/img/a.png", "https://evil.test/assets/a.png",
      "https://game.granbluefantasy.jp/raid/start.json", "https://game.granbluefantasy.jp/assets/a.html", "https://game.granbluefantasy.jp/assets/../a.png",
      "https://game.granbluefantasy.jp/assets/%2e%2e/a.png", "https://game.granbluefantasy.jp/assets/a.png?uid=123", "https://game.granbluefantasy.jp/assets/a.png#hash",
      "https://game.granbluefantasy.jp@evil.test/assets/a.png", "https://game.granbluefantasy.jp:443/assets/a.png"})
    Require(!Eligible({bad, "GET", {}}), "unsafe URL admitted to static cache");
  Require(!Eligible({url, "POST", {}}), "POST cached");
  for (const auto* header : {"Cookie", "Authorization", "Range", "If-Range", "If-None-Match", "If-Modified-Since", "Cache-Control", "Pragma"})
    Require(!Eligible({url, "GET", {{header, "x"}}}), "private/conditional/force-refresh request cached");
  auto admitted = admit(request, 200, headers, now); Require(admitted.has_value(), "public response not admitted");
  for (int status : {206, 301, 302, 304, 401, 403, 404, 500}) Require(!admit(request, status, headers, now), "non-200 cached");
  for (const auto* header : {"Set-Cookie", "Vary", "Content-Range", "Content-Disposition", "WWW-Authenticate", "Pragma"}) {
    auto modified = headers; modified.emplace_back(header, "x"); Require(!admit(request, 200, modified, now), "unsafe response cached");
  }
  for (const auto* control : {"max-age=3600", "public, max-age=0", "public, max-age=3600, no-cache", "public, max-age=3600, private",
      "public, max-age=3600, no-store", "public, max-age=1, max-age=300", "public, max-age=garbage"}) {
    auto modified = headers; modified[1].second = control; Require(!admit(request, 200, modified, now), "freshness/private directive ignored");
  }
  for (const auto* encoding : {"gzip", "br", "deflate"}) {
    auto modified = headers; modified.emplace_back("Content-Encoding", encoding); Require(!admit(request, 200, modified, now), "ambiguous compressed body cached");
  }
  auto modified = headers; modified.emplace_back("Age", "3600"); Require(!admit(request, 200, modified, now), "upstream age ignored");
  modified.back().second = "3500"; auto aged = admit(request, 200, modified, now); Require(aged && aged->expires <= now + 100, "Age reset freshness");
  modified = headers; modified[1].second += ", s-maxage=0"; Require(!admit(request, 200, modified, now), "shared TTL zero ignored");
  modified[1].second = "public, max-age=3600, s-maxage=20";
  auto shared = admit(request, 200, modified, now); Require(shared && shared->expires <= now + 20, "shared TTL did not override max-age");
  modified = headers; modified[0].second = "text/html"; Require(!admit(request, 200, modified, now), "HTML error/login body cached");
  modified = headers; modified[3].second = "999999999"; Require(!admit(request, 200, modified, now), "oversized body admitted");
  modified = headers; modified.emplace_back("X-Test", "a\r\nInjected: value"); Require(!admit(request, 200, modified, now), "response header injection accepted");
  Entry entry = *admitted; entry.body = "DATA";
  const auto replay = ReplayHeaders(entry, now);
  Require(replay.find("Access-Control-Allow-Origin: *") != replay.npos && replay.find("Cross-Origin-Resource-Policy: cross-origin") != replay.npos &&
      replay.find("nosniff") != replay.npos && replay.find("Content-Length: 4") != replay.npos && replay.find("Cache-Control: no-store") != replay.npos,
      "replay dropped security headers or reset native freshness");
  Require(ReplayHeaders(entry, entry.expires).empty() && ReplayHeaders(entry, now - 1).empty(), "expired/time-reversed replay allowed");
  return entry;
}
}
