#include "proxy_preference.h"
#include <stdexcept>

namespace gbrowser::webview {
namespace {
void Require(bool value) { if (!value) throw std::runtime_error("代理选择记录异常；不重新提交，现有配置保留"); }
}
ProxyPreference::ProxyPreference(const std::filesystem::path& data) : file_(data / L"proxy-choice.state") {
  if (file_.bytes()) state_ = DecodeProxyPreference(*file_.bytes());
}
void ProxyPreference::Save(ProxyPreferenceState next) {
  const auto bytes = EncodeProxyPreference(next); Require(!failed_);
  try { file_.Save(bytes); state_ = next; } catch (...) { failed_ = true; throw; }
}
void ProxyPreference::BeginWrite(bool explicit_selection) {
  Require(!state_.uncertain || explicit_selection);
  auto next = state_; next.uncertain = true; Save(next);
}
void ProxyPreference::Matched(ProxyAction action, const std::string& custom_name) { Save({action, false, custom_name}); }
void ProxyPreference::NoWrite() { auto next = state_; next.uncertain = false; Save(next); }
}
