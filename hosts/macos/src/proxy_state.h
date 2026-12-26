#pragma once
#include "local_store.h"
#include "proxy_preference_model.h"
namespace starryfish::mac {
class ProxyPreference {
 public:
  explicit ProxyPreference(std::shared_ptr<PrivateDirectory> profile):file_(std::move(profile),"proxy-choice.state") {
    if(file_.bytes()) state_=gbrowser::DecodeProxyPreference(*file_.bytes());
  }
  const gbrowser::ProxyPreferenceState& state() const { return state_; }
  void BeginWrite(bool explicit_selection) {
    if(state_.uncertain && !explicit_selection) throw StorageFailure();
    auto next=state_; next.uncertain=true; Save(next);
  }
  void Matched(gbrowser::ProxyAction action,const std::string& custom) { Save({action,false,custom}); }
  void NoWrite() { auto next=state_; next.uncertain=false; Save(next); }
 private:
  void Save(const gbrowser::ProxyPreferenceState& next) { file_.Save(gbrowser::EncodeProxyPreference(next)); state_=next; }
  AtomicState file_;
  gbrowser::ProxyPreferenceState state_;
};
// Prepared before starting CEF on a genuinely empty profile. A started reset
// is never retried, even when its worker reply was lost across a crash.
inline bool PrepareProxySetup(const std::shared_ptr<PrivateDirectory>& profile,bool empty_browser) {
  const auto started=profile->Read("zeroomega-initialization.started"), prepared=profile->Read("zeroomega-initialization.prepared");
  if((started && !started->empty()) || (prepared && !prepared->empty())) throw StorageFailure();
  if(started) return false;
  if(prepared) return true;
  if(!empty_browser) return false;
  profile->CreateFile("zeroomega-initialization.prepared",""); return true;
}
inline void BeginProxySetup(const std::shared_ptr<PrivateDirectory>& profile) {
  if(profile->Read("zeroomega-initialization.prepared")!=std::optional<std::string>("")) throw StorageFailure();
  profile->CreateFile("zeroomega-initialization.started","");
}
}
