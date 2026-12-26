#import <Foundation/Foundation.h>
#include "profile_transfer.h"
#include "page_settings.h"
#include <iostream>
#include <unistd.h>

namespace {
void Check(bool ok) { if (!ok) throw std::runtime_error("Profile transfer fixture failed"); }
template<class F> void Reject(F f) {
  try { f(); } catch (...) { return; }
  Check(false);
}
}
int main() {
  using namespace starryfish::mac;
  using namespace gbrowser;
  @autoreleasepool {
    try {
      char directory[] = "/private/tmp/starryfish-transfer-XXXXXX";
      Check(mkdtemp(directory));
      auto root = std::make_shared<PrivateDirectory>(directory);
      auto data = PrivateDirectory::CreateUnder(root->path(), "Data");
      starryfish::mac::ProfileStore store(data->path());
      const auto original = store.selected();
      ProfileSettings settings;
      settings.scripts = {true,false};
      settings.panes.game_width = 1440; settings.panes.game_dpi = 144; settings.panes.dual = true;
      settings.dark = true; settings.skill = true;
      const auto bytes = EncodeProfile("Synthetic", settings);
      SensitiveBytes pass(BackupBytes(32, 11)), wrong(BackupBytes(32, 12));
      const auto archive = root->path() / "fixture.sfprofile";
      WriteProfileArchive(archive, bytes, pass);
      Reject([&]{ WriteProfileArchive(archive, bytes, pass); });
      Reject([&]{ ReadProfileArchive(archive, wrong); });
      Reject([&]{ ImportProfile(store, "Malformed", SensitiveBytes(BackupBytes{123,125})); });
      Check(store.profiles().size() == 1);
      const auto id = ImportProfile(store, "Imported", ReadProfileArchive(archive, pass));
      Check(store.profiles().size() == 2 && original == store.selected());
      Check(SettingsDirectory(data,store.OpenProfile(original)) == data);
      auto profile = store.OpenProfile(id);
      auto files = SettingsDirectory(data,profile);
      Check(files != data && files->Read("panes.state") == "SF-MAC-PANES-1\n1 960\n");
      Check(files->Read("window.state") == "SF-MAC-WINDOW-1\n1200 800 1 0\n");
      Check(files->Read("skill-overlay.state") == "ON\n");
      PageSettings scripts; scripts.Load(profile);
      Check(scripts.state && scripts.enabled == settings.scripts);
      Check(PrivateDirectory(profile->path() / "Browser").Empty());
      std::cout << "PASS profile transfer and isolated settings\n";
      return 0;
    } catch (...) { return 1; }
  }
}
