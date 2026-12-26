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
    {Shortcut::Back, 0x25, false, false, true},
    {Shortcut::Forward, 0x27, false, false, true},
};
Shortcut MatchShortcut(int key, bool primary, bool shift, bool alt, bool unsupported_modifier = false);

}  // namespace starryfish::browser
