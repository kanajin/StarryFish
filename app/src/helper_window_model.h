#pragma once
#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace gbrowser::helper {
enum class WindowRole {Tarou,Arcarum};
inline constexpr size_t kWindowLimit=4;
inline constexpr std::array<std::string_view,12> kTarouWindows{
  "ArtifactBox","ArtifactRule","BuildCompare","DungeonMap","ExportRecord","GachaRecord",
  "NpcDetail","RecoveryItem","RewardList","SampoSetup","SupportSummon","TeamraidRecord"};
inline std::vector<std::string> WindowEntries(WindowRole role){
  if(role==WindowRole::Arcarum)return {"src/panel/index.html"};
  std::vector<std::string> entries;
  if(role==WindowRole::Tarou)for(auto name:kTarouWindows)entries.push_back("src/views/popup/main.html?"+std::string(name));
  return entries;
}
// The caller independently proves the live source document, profile and held
// asset. An allowed URL alone never grants a native-window capability.
inline std::optional<std::string> WindowEntry(WindowRole role,const std::string& origin,const std::string& url){
  if(origin.size()!=51 || origin.rfind("chrome-extension://",0)!=0 ||
      !std::all_of(origin.begin()+19,origin.end(),[](char c){return c>='a' && c<='p';}))return {};
  for(const auto& entry:WindowEntries(role))if(url==origin+'/'+entry)return entry;
  return {};
}
inline bool WindowPage(const std::string& expected,const std::string& url){
  if(url.size()>4096 || !std::all_of(url.begin(),url.end(),[](unsigned char c){return c>=0x21 && c<=0x7e && c!='\\';}))return false;
  return url==expected || url.rfind(expected+'#',0)==0;
}
}
