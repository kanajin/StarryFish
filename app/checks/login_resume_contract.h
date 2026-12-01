#pragma once
#include "../src/login_resume_model.h"
#include <stdexcept>
namespace gbrowser::checks {
template<class Char> void LoginResumeContractFor(){
  const auto text=[](const char* value){const std::string s(value);return std::basic_string<Char>(s.begin(),s.end());};
  const auto check=[](bool value){if(!value)throw std::runtime_error("login resume contract failed");};
  for(const auto* url:{"https://game.granbluefantasy.jp/","https://game.granbluefantasy.jp/#","https://game.granbluefantasy.jp/#mypage","https://game.granbluefantasy.jp/#top","https://game.granbluefantasy.jp/#login","https://game.granbluefantasy.jp/#title","https://gbf.game.mbga.jp/"})check(login::ResumeEntry<Char>(text(url)));
  for(const auto* url:{"https://game.granbluefantasy.jp/#raid_multi/1","https://game.granbluefantasy.jp/?code=synthetic","https://connect.mobage.jp/","http://game.granbluefantasy.jp/","https://game.granbluefantasy.jp.evil.invalid/","https://game.granbluefantasy.jp/oauth/callback","https://game.granbluefantasy.jp/#mypage?state=synthetic"})check(!login::ResumeEntry<Char>(text(url)));
  const login::Resume<Char> state{1,4,9,text("https://game.granbluefantasy.jp/#mypage")};
  const login::Resume<Char> fixed{0,4,9,state.source};
  check(state.Matches(1,4,9,state.source) && fixed.Matches(0,4,9,fixed.source));
  check(!login::Resume<Char>{}.Matches(0,0,0,text("")));
  check(!state.Matches(2,4,9,state.source) && !state.Matches(1,5,9,state.source) && !state.Matches(1,4,10,state.source) && !state.Matches(1,4,9,text("https://game.granbluefantasy.jp/#title")));
}
inline void LoginResumeContract(){LoginResumeContractFor<char>();LoginResumeContractFor<wchar_t>();}
}
