#pragma once
#include "local_store.h"
#include "page_features.h"

namespace starryfish::mac {
// The CEF extension list is fixed before the browser process starts.
struct PageSettings {
  gbrowser::PageFeatures enabled;
  std::shared_ptr<AtomicState> state;
  static constexpr std::string_view kFormat = "SF-MAC-SCRIPTS-1\n";

  void Load(const std::shared_ptr<PrivateDirectory>& profile) {
    try {
      state = std::make_shared<AtomicState>(profile, "scripts.state");
      enabled = {};
      if (!state->bytes()) return;
      std::string_view bytes(*state->bytes());
      if (!bytes.starts_with(kFormat)) throw StorageFailure();
      auto flags = gbrowser::PageFeatures::Decode(bytes.substr(kFormat.size()));
      if (!flags) throw StorageFailure();
      enabled = *flags;
    } catch (...) {
      state.reset();
      enabled = {false, false};
    }
  }
  void Save(gbrowser::PageFeatures next) {
    if (!state) throw StorageFailure();
    state->Save(std::string(kFormat) + next.Encode());
    enabled = next;
  }
  std::string Bundle() const {
    if (enabled.bookmarks) return enabled.translation ? "Scripts" : "ScriptsBookmarks";
    return enabled.translation ? "ScriptsTranslation" : "";
  }
};
}  // namespace starryfish::mac
