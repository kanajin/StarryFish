#pragma once
#include "desktop_settings.h"
#include "game_shortcuts.h"
#include "local_store.h"
#include "page_features.h"
#include "profile_archive.h"
#include "proxy_preference_model.h"
#include <functional>

namespace starryfish::mac {
struct ProfileSettings {
  settings::WindowState window;
  settings::PaneState panes;
  bool dark = false, alternate = false, hide_loading = false, cache = true, skill = false;
  bool arcarum_floating = false;
  int arcarum_width = 360;
  gbrowser::PageFeatures scripts;
  gbrowser::characters::Bindings keys = gbrowser::characters::Defaults();
  gbrowser::ProxyPreferenceState proxy;
};
gbrowser::SensitiveBytes EncodeProfile(const std::string& name, const ProfileSettings& settings);
std::string ImportProfile(ProfileStore& store, const std::string& name, const gbrowser::SensitiveBytes& data);
std::shared_ptr<PrivateDirectory> SettingsDirectory(const std::shared_ptr<PrivateDirectory>& root,
                                                    const std::shared_ptr<PrivateDirectory>& profile);
struct TransferResult { bool completed = false; std::string created; };
TransferResult TransferDialog(ProfileStore& store, const ProfileSettings& current, bool importing,
                              const std::function<bool()>& available);
}
