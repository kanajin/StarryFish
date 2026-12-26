#pragma once
#include <algorithm>
#include <string_view>

namespace gbrowser {
template<class Char> bool CopyableGameRoute(std::basic_string_view<Char> url) {
  const auto starts=[url](std::string_view prefix) {
    return url.size()>=prefix.size() && std::equal(prefix.begin(),prefix.end(),url.begin());
  };
  return url.size()<=8192 && std::none_of(url.begin(),url.end(),[](Char ch){return ch==0||ch=='\r'||ch=='\n'||ch=='\t';}) &&
    (starts("https://game.granbluefantasy.jp/#") || starts("https://gbf.game.mbga.jp/#"));
}
enum class GameCopy { None, Navigate, Reload };
template<class Char> GameCopy PlanGameCopy(std::basic_string_view<Char> primary,std::basic_string_view<Char> secondary) {
  if(!CopyableGameRoute(primary)) return GameCopy::None;
  return primary==secondary?GameCopy::Reload:GameCopy::Navigate;
}
// The asynchronous execution rechecks the live top document. No route is
// remembered or recreated; the game retains control of redirects/history.
inline std::string_view GameHistorySource(bool forward) {
  return forward ?
    R"((()=>{if(window===window.top&&location.pathname==='/'&&location.hash&&['https://game.granbluefantasy.jp','https://gbf.game.mbga.jp'].includes(location.origin))history.forward();})();)" :
    R"((()=>{if(window===window.top&&location.pathname==='/'&&location.hash&&['https://game.granbluefantasy.jp','https://gbf.game.mbga.jp'].includes(location.origin))history.back();})();)";
}
}
