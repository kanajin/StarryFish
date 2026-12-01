#pragma once
#include "gbf_policy.h"
#include <string_view>
namespace gbrowser::bookmark {
// A name is only a classification. Hosts still require the runtime gesture,
// current top-level source and browser/navigation identity before attaching.
template<class Char> bool IsWindowName(std::basic_string_view<Char> name) {
  constexpr std::string_view prefix="gbrowser-bookmark-middle-";
  if(name.size()!=prefix.size()+36) return false;
  for(size_t i=0;i<prefix.size();++i) if(name[i]!=static_cast<Char>(prefix[i])) return false;
  const auto id=name.substr(prefix.size());
  for(size_t i=0;i<id.size();++i) {
    if(i==8 || i==13 || i==18 || i==23) {if(id[i]!=Char('-')) return false;}
    else if(!((id[i]>=Char('0') && id[i]<=Char('9')) || (id[i]>=Char('a') && id[i]<=Char('f')))) return false;
  }
  return true;
}
inline bool IsNavigation(RunMode mode,const std::string& source,const std::string& target,bool gesture,bool main_frame) {
  return mode==RunMode::GbfOpenNetwork && gesture && main_frame && source.size()<=8192 && target.size()<=8192 &&
      IsGbfPageUrl(source) && IsBrowserNetworkUrl(target) && !IsGbfLoginUrl(target);
}
}
