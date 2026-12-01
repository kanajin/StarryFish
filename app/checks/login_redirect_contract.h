#pragma once
#include "../src/login_redirect_model.h"
#include <stdexcept>
namespace gbrowser::checks {
inline const std::string kLoginFixtureStart="https://connect.mobage.jp/connect/1.0/services/authorize?client_id=12016007-2&response_type=code%20token&scope=openid%20common_api&redirect_uri=https%3A%2F%2Fgame.granbluefantasy.jp%2Fauthentication&state=synthetic&prompt=consent&theme=default&custom_theme=grbl&appearance_version=1&display=page&client_origin_uri=https%3A%2F%2Fgame.granbluefantasy.jp&sdk_name=mobage-jssdk&sdk_version=3.10.1";
inline const std::string kLoginFixtureBridge="https://www.mbga.jp/_connect_immediate_login?state=synthetic&redirect_uri=https%3A%2F%2Fconnect.mobage.jp%2Ffederated%2Flogin%2Fmobage%2Fcallback";
inline const std::string kLoginFixtureFederated="https://connect.mobage.jp/federated/login/mobage";
inline void LoginRedirectContract(){
  const auto check=[](bool value){if(!value)throw std::runtime_error("login redirect contract failed");};
  using namespace std::chrono;const LoginRedirect::Clock::time_point now{};
  const auto fresh=[&]{return LoginRedirect("https://game.granbluefantasy.jp/#mypage",kLoginFixtureStart,now);};
  auto state=fresh();check(!state.Allows(kLoginFixtureBridge,"GET",true,true,false,now));
  check(state.Begin(kLoginFixtureFederated,kLoginFixtureBridge,"GET",302,true,true,false,now));
  check(state.Allows(kLoginFixtureBridge,"GET",true,true,false,now+seconds(59)) && !state.Allows(kLoginFixtureBridge,"GET",true,true,false,now+seconds(60)));
  check(!state.Begin(kLoginFixtureFederated,kLoginFixtureBridge,"GET",302,true,true,false,now));
  check(state.Completed(kLoginFixtureBridge) && !state.Completed(kLoginFixtureFederated));
  check(state.Navigation(kLoginFixtureStart,false) && !state.Navigation(kLoginFixtureFederated,false) && state.Navigation(kLoginFixtureFederated,true));
  for(int status:{200,301,303,307,308})check(!fresh().Begin(kLoginFixtureFederated,kLoginFixtureBridge,"GET",status,true,true,false,now));
  check(!fresh().Begin(kLoginFixtureFederated,kLoginFixtureBridge,"POST",302,true,true,false,now));
  check(!fresh().Begin(kLoginFixtureFederated,kLoginFixtureBridge,"GET",302,false,true,false,now));
  check(!fresh().Begin(kLoginFixtureFederated,kLoginFixtureBridge,"GET",302,true,false,false,now));
  check(!fresh().Begin(kLoginFixtureFederated,kLoginFixtureBridge,"GET",302,true,true,true,now));
  check(!fresh().Begin(kLoginFixtureFederated,kLoginFixtureBridge,"GET",302,true,true,false,now+seconds(60)));
  check(!fresh().Begin(kLoginFixtureFederated+"#fragment",kLoginFixtureBridge,"GET",302,true,true,false,now));
  check(!fresh().Begin("https://connect.mobage.jp/login",kLoginFixtureBridge,"GET",302,true,true,false,now));
  check(!fresh().Begin(kLoginFixtureFederated,kLoginFixtureBridge+"&extra=1","GET",302,true,true,false,now));
  check(!LoginRedirect("https://invalid.test/",kLoginFixtureStart,now).Begin(kLoginFixtureFederated,kLoginFixtureBridge,"GET",302,true,true,false,now));
  check(!LoginRedirect("https://game.granbluefantasy.jp/","https://connect.mobage.jp/login",now).Begin(kLoginFixtureFederated,kLoginFixtureBridge,"GET",302,true,true,false,now));
  check(!state.Allows(kLoginFixtureBridge,"POST",true,true,false,now) && !state.Allows(kLoginFixtureBridge,"GET",false,true,false,now) && !state.Allows(kLoginFixtureBridge,"GET",true,false,false,now) && !state.Allows(kLoginFixtureBridge,"GET",true,true,true,now));
}
}
