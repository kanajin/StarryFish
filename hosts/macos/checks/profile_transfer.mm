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
    int phase = 1;
    try {
      char directory[] = "/private/tmp/starryfish-transfer-XXXXXX";
      Check(mkdtemp(directory));
      auto root = std::make_shared<PrivateDirectory>(directory);
      auto data = PrivateDirectory::CreateUnder(root->path(), "Data");
      auto catalogue = std::make_unique<starryfish::mac::ProfileStore>(data->path());
      auto& store = *catalogue;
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
      phase = 2;
      const auto imported = ImportProfile(store, "Imported", ReadProfileArchive(archive, pass));
      Check(store.profiles().size() == 2 && original == store.selected());
      Check(SettingsDirectory(data,store.OpenProfile(original)) == data);
      auto profile = store.OpenProfile(imported);
      auto files = SettingsDirectory(data,profile);
      Check(files != data && files->Read("panes.state") == "SF-MAC-PANES-1\n1 960\n");
      Check(files->Read("window.state") == "SF-MAC-WINDOW-1\n1200 800 1 0\n");
      Check(files->Read("skill-overlay.state") == "ON\n");
      PageSettings scripts; scripts.Load(profile);
      Check(scripts.state && scripts.enabled == settings.scripts);
      Check(PrivateDirectory(profile->path() / "Browser").Empty());
      // Synthetic Windows layout with an extension role, local + sync rows,
      // an extension page and one supported game origin. Unlisted site keys
      // and partitions must not survive the new-profile projection.
      NSData* raw = [NSData dataWithBytes:bytes.bytes().data() length:bytes.bytes().size()];
      NSMutableDictionary* doc = [NSJSONSerialization JSONObjectWithData:raw
                                              options:NSJSONReadingMutableContainers error:nil];
      doc[@"extensions"][1][@"local"][@"buff"]=@[@101,@202];
      doc[@"extensions"][2][@"local"][@"theme"]=@"light";
      doc[@"extensions"][1][@"sync"][@"marked"]=@YES;
      doc[@"extensions"][1][@"page"][@"panel"]=@"compact";
      NSString* origin=@"https://game.granbluefantasy.jp";
      doc[@"sites"][origin][@"gbf-bookmark:data"]=@"[\"测试🐟\"]";
      doc[@"sites"][origin][@"blhxfy:setting"]=@"{}";
      doc[@"sites"][origin][@"unrelated"]=@"discard";
      NSData* encoded=[NSJSONSerialization dataWithJSONObject:doc options:0 error:nil];
      auto begin=static_cast<const uint8_t*>(encoded.bytes);
      SensitiveBytes fixture(BackupBytes(begin,begin+encoded.length));
      Reject([&]{ ImportProfile(store,"No helper",fixture); });
      Check(store.profiles().size()==2);
      const HelperIds roles{std::string(32,'a'),std::string(32,'b')};
      phase = 3;
      const auto full=ImportProfile(store,"With helper",fixture,roles);
      phase = 31;
      Check(store.selected()==original && store.OpenProfile(full)->Read("components.verified").has_value());
      store.Activate(full);
      catalogue.reset();
      phase = 32;
      auto closed=starryfish::mac::ProfileStore::OpenExistingReadOnly(data->path());
      phase = 4;
      const auto out=CollectClosedSettings(*closed,ExportRequest{full,roles,EncodeProfile("With helper",settings)});
      NSDictionary* roundtrip=[NSJSONSerialization JSONObjectWithData:[NSData dataWithBytes:out.bytes().data()
          length:out.bytes().size()] options:0 error:nil];
      phase = 5;
      Check([roundtrip[@"extensions"][1] isEqual:doc[@"extensions"][1]]);
      Check([roundtrip[@"extensions"][2] isEqual:doc[@"extensions"][2]]);
      Check([roundtrip[@"sites"][origin][@"gbf-bookmark:data"] isEqual:doc[@"sites"][origin][@"gbf-bookmark:data"]]);
      Check([roundtrip[@"sites"][origin][@"blhxfy:setting"] isEqual:@"{}"]);
      Check(!roundtrip[@"sites"][origin][@"unrelated"]);
      std::cout << "PASS profile transfer, isolated settings and verified component round trip\n";
      return 0;
    } catch (...) { std::cerr << "profile fixture phase " << phase << " failed\n"; return 1; }
  }
}
