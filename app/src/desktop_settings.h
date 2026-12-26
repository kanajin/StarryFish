#pragma once
#include "browser_policy.h"
#include <algorithm>
#include <sstream>
#include <stdexcept>
#include <string>

// Canonical .sfprofile records, including earlier pane-state versions.
// Native storage and window placement stay in their respective hosts.
namespace starryfish::settings {
struct WindowState {
  int x = 0, y = 0, width = 1200, height = 800;
  unsigned dpi = 96, panel_percent = 50;
  bool maximized = false;
};
// Global cosmetic preference; no profile or Chromium state is changed.
std::string EncodeDarkAppearance(bool dark);
bool DecodeDarkAppearance(const std::string& bytes);
std::string EncodeBrowserLayout(bool browser_layout);
bool DecodeBrowserLayout(const std::string& bytes);
std::string EncodeHiddenLoading(bool hidden);
bool DecodeHiddenLoading(const std::string& bytes);
std::string EncodeWindowState(const WindowState& state);
WindowState DecodeWindowState(const std::string& bytes);
struct PaneState {
  bool moba_visible = true, dual = false, tarou = true, arcarum = false;
  bool tarou_detached = false;
  unsigned group_percent = 50, tarou_share = 3300;
  // Saved physical pixels plus reference DPI avoid rounding on every resize.
  // Zero is only the initial/legacy state, resolved once after window restore.
  int game_width = 0;
  unsigned game_dpi = 96;
  int tarou_width = 0;
  unsigned tarou_dpi = 96;
  bool secondary_menu_hidden = true;
  int secondary_menu_width = 0;
  unsigned secondary_menu_dpi = 96;
};
std::string EncodePaneState(const PaneState& state);
PaneState DecodePaneState(const std::string& bytes, unsigned legacy_percent = 50);

namespace detail {
inline void Require(bool ok) {
  if (!ok) throw std::runtime_error("Invalid desktop settings record");
}
inline void Validate(const WindowState& state) {
  Require(state.x >= -131072 && state.x <= 131072 && state.y >= -131072 && state.y <= 131072 &&
      state.width >= 400 && state.width <= 32768 && state.height >= 300 && state.height <= 32768 &&
      state.dpi >= 96 && state.dpi <= 768 && state.panel_percent > 0 && state.panel_percent < 100);
}
}
inline std::string EncodeWindowState(const WindowState& state) {
  detail::Validate(state);
  return "GBWV-LAYOUT-1\n" + std::to_string(state.x) + " " + std::to_string(state.y) + " " +
      std::to_string(state.width) + " " + std::to_string(state.height) + " " + std::to_string(state.dpi) + " " +
      std::to_string(state.panel_percent) + " " + (state.maximized ? "1\n" : "0\n");
}
inline WindowState DecodeWindowState(const std::string& bytes) {
  detail::Require(bytes.substr(0, 14) == "GBWV-LAYOUT-1\n");
  std::istringstream input(bytes.substr(14)); WindowState state; int maximized = -1;
  detail::Require(static_cast<bool>(input >> state.x >> state.y >> state.width >> state.height >> state.dpi >> state.panel_percent >> maximized));
  detail::Require(maximized == 0 || maximized == 1); state.maximized = maximized == 1;
  detail::Require(EncodeWindowState(state) == bytes); return state;
}
inline std::string EncodePaneState(const PaneState& state) {
  detail::Require(state.group_percent > 0 && state.group_percent < 100 && state.tarou_share > 0 && state.tarou_share < 10000);
  detail::Require(state.game_width >= 0 && state.game_width <= 32768 && state.game_dpi >= 96 && state.game_dpi <= 768);
  detail::Require(state.tarou_width >= 0 && state.tarou_width <= 32768 && state.tarou_dpi >= 96 && state.tarou_dpi <= 768);
  detail::Require(state.secondary_menu_width >= 0 && state.secondary_menu_width <= 32768 &&
      state.secondary_menu_dpi >= 96 && state.secondary_menu_dpi <= 768);
  return "GBWV-PANES-5\n" + std::string(state.moba_visible ? "1 " : "0 ") + (state.dual ? "1 " : "0 ") +
      (state.tarou ? "1 " : "0 ") + (state.arcarum ? "1 " : "0 ") + (state.tarou_detached ? "1 " : "0 ") +
      std::to_string(state.group_percent) + " " + std::to_string(state.tarou_share) + " " +
      std::to_string(state.game_width) + " " + std::to_string(state.game_dpi) + " " +
      std::to_string(state.tarou_width) + " " + std::to_string(state.tarou_dpi) + " " +
      (state.secondary_menu_hidden ? "1 " : "0 ") + std::to_string(state.secondary_menu_width) + " " +
      std::to_string(state.secondary_menu_dpi) + "\n";
}
inline PaneState DecodePaneState(const std::string& bytes, unsigned legacy_percent) {
  const bool v1 = bytes.substr(0, 13) == "GBWV-PANES-1\n", v2 = bytes.substr(0, 13) == "GBWV-PANES-2\n";
  const bool v3 = bytes.substr(0, 13) == "GBWV-PANES-3\n";
  const bool v4 = bytes.substr(0, 13) == "GBWV-PANES-4\n";
  detail::Require(v1 || v2 || v3 || v4 || bytes.substr(0, 13) == "GBWV-PANES-5\n");
  std::istringstream in(bytes.substr(13)); int m = -1, d = -1, l = 0, t = -1, a = -1, detached = 0;
  detail::Require(static_cast<bool>(in >> m >> d));
  if (v1 || v2) detail::Require(static_cast<bool>(in >> l)); // Validated then discarded: continuous linking was retired.
  detail::Require(static_cast<bool>(in >> t >> a));
  for (const auto value : {m, d, l, t, a}) detail::Require(value == 0 || value == 1);
  PaneState state{m != 0, d != 0, t != 0, a != 0};
  const auto old_flags = std::string(m ? "1 " : "0 ") + (d ? "1 " : "0 ") +
      (l ? "1 " : "0 ") + (t ? "1 " : "0 ") + (a ? "1" : "0");
  if (v1) {
    detail::Require("GBWV-PANES-1\n" + old_flags + "\n" == bytes && legacy_percent > 0 && legacy_percent < 100);
    const unsigned helpers = (t ? legacy_percent : 0) + (a ? 100U : 0);
    const unsigned games = (100 - legacy_percent) * (d ? 2U : 1U);
    state.group_percent = helpers ? (std::clamp)(helpers * 100 / (games + helpers), 1U, 99U) : legacy_percent;
    state.tarou_share = (std::clamp)(legacy_percent * 100 / (legacy_percent + 100), 1U, 99U) * 100;
  } else {
    detail::Require(static_cast<bool>(in >> detached >> state.group_percent >> state.tarou_share));
    detail::Require(detached == 0 || detached == 1); state.tarou_detached = detached == 1;
    if (v2) {
      detail::Require(state.group_percent > 0 && state.group_percent < 100 && state.tarou_share > 0 && state.tarou_share < 100);
      detail::Require("GBWV-PANES-2\n" + old_flags + (detached ? " 1 " : " 0 ") + std::to_string(state.group_percent) +
          " " + std::to_string(state.tarou_share) + "\n" == bytes);
      state.tarou_share *= 100;
    } else {
      detail::Require(static_cast<bool>(in >> state.game_width >> state.game_dpi));
      if (!v3) detail::Require(static_cast<bool>(in >> state.tarou_width >> state.tarou_dpi));
      if (v3 || v4) {
        const auto canonical = EncodePaneState(state); // Validate old bounded fields too.
        const auto end = canonical.size() - std::string(" 1 0 96\n").size() -
            (v3 ? std::string(" 0 96").size() : 0);
        detail::Require(std::string(v3 ? "GBWV-PANES-3\n" : "GBWV-PANES-4\n") +
            canonical.substr(13, end - 13) + "\n" == bytes);
      } else {
        int hidden = -1;
        detail::Require(static_cast<bool>(in >> hidden >> state.secondary_menu_width >> state.secondary_menu_dpi));
        detail::Require(hidden == 0 || hidden == 1); state.secondary_menu_hidden = hidden != 0;
        detail::Require(EncodePaneState(state) == bytes);
      }
    }
  }
  return state;
}
inline std::string EncodeDarkAppearance(bool dark) { return dark ? "GBWV-APPEARANCE-1\ndark\n" : "GBWV-APPEARANCE-1\nlight\n"; }
inline std::string EncodeBrowserLayout(bool browser_layout) {
  return browser_layout ? "GBWV-LAYOUT-1\n2\n" : "GBWV-LAYOUT-1\n1\n";
}
inline bool DecodeBrowserLayout(const std::string& bytes) {
  detail::Require(bytes == EncodeBrowserLayout(false) || bytes == EncodeBrowserLayout(true));
  return bytes == EncodeBrowserLayout(true);
}
inline bool DecodeDarkAppearance(const std::string& bytes) {
  detail::Require(bytes == EncodeDarkAppearance(false) || bytes == EncodeDarkAppearance(true));
  return bytes == EncodeDarkAppearance(true);
}
inline std::string EncodeHiddenLoading(bool hidden) {
  return starryfish::browser::EncodeHiddenLoading(hidden);
}
inline bool DecodeHiddenLoading(const std::string& bytes) {
  const auto hidden = starryfish::browser::DecodeHiddenLoading(bytes);
  detail::Require(hidden.has_value());
  return *hidden;
}

}  // namespace starryfish::settings
