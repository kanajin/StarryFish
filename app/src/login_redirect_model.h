#pragma once
#include "gbf_policy_rules.h"
#include <chrono>
#include <string>
namespace gbrowser {
bool IsGbfLoginBridgeStart(const std::string&,const std::string&);
bool IsGbfLoginBridgeUrl(const std::string&);
// The owner independently pins browser/profile/opener identity and synchronizes
// access. This grants one observed 302 GET, never a standalone URL capability.
struct LoginRedirect {
  using Clock=std::chrono::steady_clock;
  std::string initial,target;
  bool used=false;
  Clock::time_point deadline{};
  LoginRedirect()=default;
  LoginRedirect(const std::string& source,const std::string& first,Clock::time_point now=Clock::now()){
    if(IsGbfLoginBridgeStart(source,first)){initial=first;deadline=now+std::chrono::seconds(60);}
  }
  bool Begin(const std::string& source,const std::string& destination,const std::string& method,int status,bool navigation,bool main,bool download,Clock::time_point now=Clock::now()){
    if(initial.empty() || used || now>=deadline || method!="GET" || status!=302 || !navigation || !main || download ||
        policy_detail::HttpsHost(source)!="connect.mobage.jp" || policy_detail::UrlPath(source)!="/federated/login/mobage" ||
        source.find('#')!=source.npos || !IsGbfLoginBridgeUrl(destination))return false;
    target=destination;used=true;return true;
  }
  bool Allows(const std::string& destination,const std::string& method,bool navigation,bool main,bool download,Clock::time_point now=Clock::now())const{
    return !initial.empty() && used && !target.empty() && target==destination && now<deadline && method=="GET" && navigation && main && !download;
  }
  bool Completed(const std::string& source)const{return used && target==source;}
  bool Navigation(const std::string& url,bool redirect)const{return redirect || initial==url;}
};
}
