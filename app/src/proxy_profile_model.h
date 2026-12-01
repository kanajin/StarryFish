#pragma once
#include <cstdint>
#include <algorithm>
#include <string>
#include <string_view>
#include <stdexcept>
#include <vector>

namespace gbrowser {
inline bool ValidProxyProfileName(std::string_view name) {
  if (name.empty() || name.size()>512) return false;
  size_t units=0;
  for (size_t i=0;i<name.size();) {
    const auto first=static_cast<unsigned char>(name[i++]);
    uint32_t value=first, minimum=0; size_t remaining=0;
    if (first>=0xc2 && first<=0xdf) {value=first&31;minimum=0x80;remaining=1;}
    else if (first>=0xe0 && first<=0xef) {value=first&15;minimum=0x800;remaining=2;}
    else if (first>=0xf0 && first<=0xf4) {value=first&7;minimum=0x10000;remaining=3;}
    else if (first>=0x80) return false;
    if (remaining>name.size()-i) return false;
    for(size_t j=0;j<remaining;++j) {
      const auto next=static_cast<unsigned char>(name[i++]);
      if ((next&0xc0)!=0x80) return false;
      value=(value<<6)|(next&63);
    }
    if (value<minimum || value>0x10ffff || (value>=0xd800 && value<=0xdfff) || value<32 || value==127) return false;
    units+=value>0xffff?2:1;
    if (units>128) return false;
  }
  return true;
}
inline std::string ProxyProfileHex(std::string_view name) {
  std::string result;result.reserve(name.size()*2);
  for (unsigned char ch:name) {result.push_back("0123456789abcdef"[ch>>4]);result.push_back("0123456789abcdef"[ch&15]);}
  return result;
}
inline std::string DecodeProxyProfileHex(std::string_view hex, bool empty=false) {
  if (hex.empty() && empty) return {};
  if (hex.empty() || hex.size()>1024 || hex.size()%2) throw std::runtime_error("情景模式名称格式异常");
  std::string name;
  for (size_t i=0;i<hex.size();i+=2) {
    const auto a=std::string_view("0123456789abcdef").find(hex[i]);
    const auto b=std::string_view("0123456789abcdef").find(hex[i+1]);
    if (a==std::string_view::npos || b==std::string_view::npos) throw std::runtime_error("情景模式名称格式异常");
    name.push_back(static_cast<char>((a<<4)|b));
  }
  if (!ValidProxyProfileName(name)) throw std::runtime_error("情景模式名称格式异常");
  return name;
}
struct ProxyProfileMenu { std::vector<std::string> names; std::string current; };
inline ProxyProfileMenu DecodeProxyProfileMenu(std::string_view value) {
  if (value.size()>70000 || value.substr(0,6)!="SFPM1|") throw std::runtime_error("情景模式列表格式异常");
  const auto split=value.find('|',6);
  if (split==std::string_view::npos) throw std::runtime_error("情景模式列表格式异常");
  ProxyProfileMenu result;result.current=DecodeProxyProfileHex(value.substr(6,split-6),true);
  auto names=value.substr(split+1);
  while (!names.empty()) {
    const auto end=names.find(',');
    auto name=DecodeProxyProfileHex(names.substr(0,end));
    if (result.names.size()>=64 || std::find(result.names.begin(),result.names.end(),name)!=result.names.end())
      throw std::runtime_error("情景模式列表格式异常");
    result.names.push_back(std::move(name));
    if (end==std::string_view::npos) break;
    names.remove_prefix(end+1);
    if (names.empty()) throw std::runtime_error("情景模式列表格式异常");
  }
  if (result.names.empty() || (!result.current.empty() &&
      std::find(result.names.begin(),result.names.end(),result.current)==result.names.end()))
    throw std::runtime_error("情景模式列表格式异常");
  return result;
}
}
