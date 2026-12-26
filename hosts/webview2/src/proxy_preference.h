#pragma once
#include "user_state.h"
#include "proxy_preference_model.h"

namespace gbrowser::webview {
using gbrowser::ProxyPreferenceState;
using gbrowser::DecodeInstallChoice;
using gbrowser::EncodeProxyPreference;
using gbrowser::DecodeProxyPreference;
// Gbrowser-owned per-UDF record, never a substitute for worker/effective proxy
// readback. Persist unknown submission before dispatch to avoid restart replay.
class ProxyPreference {
 public:
  explicit ProxyPreference(const std::filesystem::path& data);
  const ProxyPreferenceState& state() const { return state_; }
  void BeginWrite(bool explicit_selection = false);
  void Matched(ProxyAction action, const std::string& custom_name = {});
  void NoWrite();
 private:
  void Save(ProxyPreferenceState next);
  UserStateFile file_;
  ProxyPreferenceState state_;
  bool failed_ = false;
};
}
