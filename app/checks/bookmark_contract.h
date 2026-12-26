#pragma once
#include "../src/bookmark_navigation_model.h"
#include <stdexcept>
namespace gbrowser::checks {
inline void BookmarkContract() {
  const auto Require=[](bool ok,const char* message){if(!ok) throw std::runtime_error(message);};
  const std::wstring name = L"gbrowser-bookmark-middle-01234567-89ab-4def-8123-456789abcdef";
  Require(bookmark::IsWindowName<wchar_t>(name) && bookmark::IsWindowName<char>("gbrowser-bookmark-middle-01234567-89ab-4def-8123-456789abcdef"), "valid bookmark classification rejected");
  for (const auto& bad : {name + L"x", std::wstring(L"_blank"), name.substr(0, name.size() - 1),
      std::wstring(L"gbrowser-bookmark-middle-01234567_89ab-4def-8123-456789abcdef"),
      std::wstring(L"gbrowser-bookmark-middle-01234567-89ab-4def-8123-456789abcdeg")})
    Require(!bookmark::IsWindowName<wchar_t>(bad), "unbounded/unknown bookmark window classification accepted");
  const std::string source = "https://game.granbluefantasy.jp/#mypage";
  const std::string target = "https://game.granbluefantasy.jp/#quest";
  Require(bookmark::IsNavigation(RunMode::GbfOpenNetwork, source, target, true, true),
      "game bookmark URL rejected");
  Require(bookmark::IsNavigation(RunMode::GbfOpenNetwork, source, "https://example.test/path", true, true),
      "normal custom bookmark URL rejected");
  for (const auto mode : {RunMode::Offline, RunMode::Gbf})
    Require(!bookmark::IsNavigation(mode, source, target, true, true), "bookmark opened outside game mode");
  Require(!bookmark::IsNavigation(RunMode::GbfOpenNetwork, source, target, false, true) &&
      !bookmark::IsNavigation(RunMode::GbfOpenNetwork, source, target, true, false),
      "script/child-frame bookmark request accepted");
  for (const auto& bad : {std::string("https://game.granbluefantasy.jp.evil.test/"),
      std::string("https://example.test/"), std::string("about:blank")})
    Require(!bookmark::IsNavigation(RunMode::GbfOpenNetwork, bad, target, true, true),
    "unrelated bookmark source accepted");
  for (const auto& bad : {std::string("javascript:alert(1)"), std::string("file:///C:/test"),
      std::string("chrome-extension://abcdefghijklmnopabcdefghijklmnop/popup.html"),
      std::string("https://connect.mobage.jp/login"), std::string("https://example.test/") + std::string(8192, 'a')})
    Require(!bookmark::IsNavigation(RunMode::GbfOpenNetwork, source, bad, true, true),
    "non-web/auth/oversized bookmark target accepted");
}
}
