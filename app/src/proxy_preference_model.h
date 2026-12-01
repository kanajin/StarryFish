#pragma once
#include "proxy_initialization.h"
#include <optional>
namespace gbrowser {
struct ProxyPreferenceState {
  std::optional<ProxyAction> choice;
  bool uncertain = false;
  std::string custom_name;
};
ProxyAction DecodeInstallChoice(const std::string& bytes);
std::string EncodeProxyPreference(const ProxyPreferenceState& state);
ProxyPreferenceState DecodeProxyPreference(const std::string& bytes);
}
