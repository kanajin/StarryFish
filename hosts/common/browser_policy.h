#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace starryfish::browser {

std::string ProductVersion();
inline constexpr char kReleasesUrl[] = "https://github.com/kanajin/StarryFish/releases";
inline constexpr size_t kCompactTabLimit = 8;  // Includes the pinned game tab.
inline constexpr size_t kMaxAddressBytes = 8192;

// Only WebView2 uses the document-created handshake (nullopt). CEF
// injects a fixed boolean, without exposing a page-to-native channel.
std::string LoadingDisplayScript(std::optional<bool> hide);
std::string EncodeHiddenLoading(bool hide);
std::optional<bool> DecodeHiddenLoading(std::string_view bytes);
std::string EncodeSkillOverlay(bool enabled);
std::optional<bool> DecodeSkillOverlay(std::string_view bytes);

// Positions refer to the visible strip. Controller slots, generations, helper
// windows and close approval stay in the host.
size_t CycleTab(size_t position, size_t count, bool previous);
size_t NeighborAfterClose(size_t position, size_t remaining);

// Normalize only explicit address submissions. Hosts must still check their
// network mode, browser parser and per-frame policy before navigating.
std::optional<std::string> SubmittedAddress(std::string_view text);
enum class Shortcut {
  None, Address, NewTab, ReopenTab, CloseTab, CloseWindow, NextTab, PreviousTab, Back, Forward, Reload, ReloadFresh,
  Find, FindNext, FindPrevious, ZoomIn, ZoomOut, ZoomReset
};

// Virtual-key values are shared by WebView2 and CEF. Other event sources
// translate their platform keys and primary modifier at the adapter boundary.
struct Binding {
  Shortcut action;
  int key;
  bool primary, shift, alt;
};
inline constexpr Binding kWindowBindings[] = {
    {Shortcut::NewTab, 'T', true, false, false},
    {Shortcut::CloseTab, 'W', true, false, false},
    {Shortcut::NextTab, 0x09, true, false, false},
    {Shortcut::PreviousTab, 0x09, true, true, false},
    {Shortcut::Address, 'L', true, false, false},
    {Shortcut::Reload, 0x74, false, false, false},  // F5
    {Shortcut::Reload, 'R', true, false, false},
    {Shortcut::ReloadFresh, 'R', true, true, false},
    {Shortcut::ReloadFresh, 0x74, true, false, false},
    {Shortcut::ReloadFresh, 0x74, false, true, false},
    {Shortcut::Find, 'F', true, false, false},
    {Shortcut::FindNext, 'G', true, false, false},
    {Shortcut::FindPrevious, 'G', true, true, false},
    {Shortcut::FindNext, 0x72, false, false, false},  // F3
    {Shortcut::FindPrevious, 0x72, false, true, false},
    {Shortcut::Back, 0x25, false, false, true},
    {Shortcut::Forward, 0x27, false, false, true},
};
// Find-next applies only to the same query on the same live document.
// A new tab, navigation or closed search starts at the first match again.
class PageSearch {
 public:
  bool Accept(int browser, std::string_view query) {
    if (browser <= 0 || query.empty() || query.size() > 4096 || query.find('\0') != query.npos) return false;
    repeat_ = owner_ == browser && query == query_;
    owner_ = browser;
    query_.assign(query);
    return true;
  }
  bool repeat() const { return repeat_; }
  const std::string& query() const { return query_; }
  void End(int browser) {
    if (browser == owner_) { owner_ = 0; repeat_ = false; }
  }
 private:
  int owner_ = 0;
  bool repeat_ = false;
  std::string query_;
};

Shortcut MatchShortcut(int key, bool primary, bool shift, bool alt, bool unsupported_modifier = false);

}  // namespace starryfish::browser
