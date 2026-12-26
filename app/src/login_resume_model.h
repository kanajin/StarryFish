#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
namespace gbrowser::login {
// Only known game entry routes; callbacks, battle URLs and queries never replay.
template<class Char> bool ResumeEntry(std::basic_string_view<Char> url){
  for(const std::string_view origin:{"https://game.granbluefantasy.jp/","https://gbf.game.mbga.jp/"}){
    if(url.size()<origin.size() || !std::equal(origin.begin(),origin.end(),url.begin()))continue;
    const auto route=url.substr(origin.size());
    for(const std::string_view allowed:{"","#","#mypage","#title","#login","#top"})
      if(route.size()==allowed.size() && std::equal(allowed.begin(),allowed.end(),route.begin()))return true;
    return false;
  }
  return false;
}
template<class Char> struct Resume {
  uint64_t generation=0,navigation=0,attempt=0;
  std::basic_string<Char> source;
  bool SameSource(uint64_t current_generation,uint64_t current_navigation,uint64_t current_attempt,std::basic_string_view<Char> current_source)const{
    return attempt && generation==current_generation && navigation==current_navigation && attempt==current_attempt && source==current_source;
  }
  bool Matches(uint64_t current_generation,uint64_t current_navigation,uint64_t current_attempt,std::basic_string_view<Char> current_source)const{
    return SameSource(current_generation,current_navigation,current_attempt,current_source) && ResumeEntry<Char>(source);
  }
};
}
