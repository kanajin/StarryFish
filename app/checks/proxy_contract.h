#pragma once
#include "../src/proxy_profile_model.h"
#include "../src/proxy_preference_model.h"
#include <stdexcept>
namespace gbrowser::checks {
inline void ProxyContract() {
  const auto check=[](bool value){if(!value) throw std::runtime_error("proxy contract failed");};
  const auto rejected=[&](auto action){bool failed=false;try{action();}catch(const std::exception&){failed=true;}check(failed);};
  for(const std::string name:{"direct","岛风go","synthetic|, profile", "🦀"}) {
    check(ValidProxyProfileName(name));check(DecodeProxyProfileHex(ProxyProfileHex(name))==name);
    for(bool uncertain:{false,true}) {
      const ProxyPreferenceState state{ProxyAction::Custom,uncertain,name};
      const auto decoded=DecodeProxyPreference(EncodeProxyPreference(state));
      check(decoded.choice==state.choice && decoded.uncertain==uncertain && decoded.custom_name==name);
    }
  }
  check(ValidProxyProfileName(std::string(128,'a')) && !ValidProxyProfileName(std::string(129,'a')));
  std::string supplementary;for(int i=0;i<64;++i) supplementary+="🦀";
  check(ValidProxyProfileName(supplementary) && !ValidProxyProfileName(supplementary+"x"));
  for(const std::string bad:{"","a\n", "\x7f", "\xc0\xaf", "\xe0\x80\xaf", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf0\x9f", "\x80"})
    check(!ValidProxyProfileName(bad));
  check(!ValidProxyProfileName(std::string("a\0b",3)));
  const auto menu=DecodeProxyProfileMenu("SFPM1|646972656374|646972656374,e5b29be9a38e676f");
  check(menu.names.size()==2 && menu.current=="direct" && menu.names[1]=="岛风go");
  for(const std::string bad:{"SFPM1||", "SFPM1||646972656374,", "SFPM1|61|646972656374", "SFPM1||61,61", "SFPM1||6A", "SFPM1||eda080"})
    rejected([&]{DecodeProxyProfileMenu(bad);});
  for(const auto choice:{std::optional<ProxyAction>{},std::optional<ProxyAction>{ProxyAction::Direct},std::optional<ProxyAction>{ProxyAction::Acgpower},std::optional<ProxyAction>{ProxyAction::Island}})
    for(bool uncertain:{false,true}) {const auto bytes=EncodeProxyPreference({choice,uncertain,{}});check(EncodeProxyPreference(DecodeProxyPreference(bytes))==bytes);}
  for(const std::string bad:{"", "GBWV-PROXY-1\ndirect 2\n", "GBWV-PROXY-1\ndirect 0\nextra", "GBWV-PROXY-2\neda080 0\n"}) rejected([&]{DecodeProxyPreference(bad);});
  rejected([&]{EncodeProxyPreference({ProxyAction::Initialize,false,{}});});
  rejected([&]{EncodeProxyPreference({ProxyAction::Direct,false,"unexpected"});});
}
}
