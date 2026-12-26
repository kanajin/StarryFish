#include "browser_policy.h"
#include "gbf_policy.h"
#include "loading_script.h"

#include <algorithm>
#include <stdexcept>

namespace starryfish::browser {

std::string ProductVersion() { return STARRYFISH_VERSION; }

std::string LoadingDisplayScript(std::optional<bool> hide) {
  return std::string(kLoadingDisplayScript) + (!hide ? "();" : *hide ? "(true);" : "(false);");
}

std::string EncodeHiddenLoading(bool hide) {
  return hide ? "STARRYFISH-LOADING-1\nhidden\n" : "STARRYFISH-LOADING-1\nvisible\n";
}
std::optional<bool> DecodeHiddenLoading(std::string_view bytes) {
  if (bytes == EncodeHiddenLoading(true)) return true;
  if (bytes == EncodeHiddenLoading(false)) return false;
  return {};
}

std::string EncodeSkillOverlay(bool enabled) { return enabled ? "ON\n" : "OFF\n"; }
std::optional<bool> DecodeSkillOverlay(std::string_view bytes) {
  if (bytes == EncodeSkillOverlay(true)) return true;
  if (bytes == EncodeSkillOverlay(false)) return false;
  return {};
}

size_t CycleTab(size_t position, size_t count, bool previous) {
  if (position >= count) throw std::out_of_range("No active tab in the strip");
  if (previous) return position ? position - 1 : count - 1;
  return position + 1 == count ? 0 : position + 1;
}

size_t NeighborAfterClose(size_t position, size_t remaining) {
  if (!remaining || position > remaining) throw std::out_of_range("No neighboring tab");
  return std::min(position, remaining - 1);
}

std::optional<std::string> SubmittedAddress(std::string_view text) {
  const auto first = text.find_first_not_of(' ');
  if (first == std::string_view::npos || text.size() > kMaxAddressBytes) return {};
  text = text.substr(first, text.find_last_not_of(' ') - first + 1);
  if (text == "about:blank") return std::string(text);
  std::string url;
  if (text.substr(0, 8) != "https://" && text.substr(0, 7) != "http://") {
    if (text.find("://") != std::string_view::npos) return {};
    url = "https://";
  }
  url.append(text);
  if (!gbrowser::IsBrowserNetworkUrl(url)) return {};
  // Explicit and inferred schemes have the same port rules. The host's
  // browser parser remains responsible for canonicalizing IPv6 addresses.
  auto authority = std::string_view(url).substr(url.find("://") + 3);
  authority = authority.substr(0, authority.find_first_of("/?#"));
  auto colon = authority.find(':');
  if (authority.front() == '[') {
    const auto close = authority.find(']');
    if (close == std::string_view::npos || close <= 1 || colon >= close) return {};
    colon = close + 1 < authority.size() ? close + 1 : std::string_view::npos;
  } else if (authority.find_first_of("[]") != std::string_view::npos) {
    return {};
  }
  if (colon != std::string_view::npos) {
    if (authority[colon] != ':' || colon + 1 == authority.size()) return {};
    unsigned port = 0;
    for (char ch : authority.substr(colon + 1)) {
      if (ch < '0' || ch > '9') return {};
      port = port * 10 + (ch - '0');
      if (port > 65535) return {};
    }
  }
  return url;
}

Shortcut MatchShortcut(int key, bool primary, bool shift, bool alt, bool unsupported_modifier) {
  if (unsupported_modifier) return Shortcut::None;
  for (const auto& binding : kWindowBindings) {
    if (key == binding.key && primary == binding.primary && shift == binding.shift && alt == binding.alt)
      return binding.action;
  }
  if (alt) return Shortcut::None;
  if (key == 0x74) return Shortcut::ReloadFresh;
  if (!primary) return Shortcut::None;
  if (key == 0xbb || (key == 0x6b && !shift)) return Shortcut::ZoomIn;  // OEM_PLUS, ADD
  if (shift && key == 'T') return Shortcut::ReopenTab;
  if (shift && key == 'W') return Shortcut::CloseWindow;
  if (shift) return Shortcut::None;
  if (key == 0xbd || key == 0x6d) return Shortcut::ZoomOut;  // OEM_MINUS, SUBTRACT
  if (key == '0' || key == 0x60) return Shortcut::ZoomReset;
  return Shortcut::None;
}

}  // namespace starryfish::browser
