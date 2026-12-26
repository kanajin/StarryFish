#include "shell_model.h"
#include "browser_policy.h"
#include "game_navigation.h"
#include "page_features.h"
#include "profile_packet.h"
#include "update_asset.h"
#include "desktop_settings.h"
#include "model_canvas_policy.h"
#include "extension_version.h"
#include "gbf_policy.h"
#include "bookmark_contract.h"
#include "character_shortcuts_contract.h"
#include "helper_target_contract.h"
#include "login_resume_contract.h"
#include "pane_geometry_contract.h"
#include "dual_pane_model.h"
#include "proxy_contract.h"
#include "skill_overlay_contract.h"
#include "skill_cooldown_model.h"
#include <iostream>
#include <stdexcept>

namespace { void Check(bool ok) { if (!ok) throw std::runtime_error("Shell model check failed"); } }
int main() {
  using namespace starryfish::shell;
  try {
    using namespace starryfish::browser;
    for (auto invalid : {"", "1.", ".1", "1.02", "1.2.3.0.0", "0.0.0.0", "v1", "1.-1", "65536", "1a"})
      Check(!ParseExtensionVersion(invalid));
    Check(ParseExtensionVersion("1.2") == ParseExtensionVersion("1.2.0.0"));
    Check(ParseExtensionVersion("1.10.0").value() > ParseExtensionVersion("1.9.65535.65535").value());
    Check(ParseExtensionVersion("0.0.1").value() < ParseExtensionVersion("1").value());
    {
      const std::string hex(64, 'a'), line = hex + "  file.zip\n";
      Check(starryfish::update::MatchesChecksum(line, "file.zip", hex));
      Check(!starryfish::update::MatchesChecksum(line+line, "file.zip", hex));
      Check(!starryfish::update::MatchesChecksum(line, "other.zip", hex));
      Check(!starryfish::update::MatchesChecksum(hex+"  ../file.zip\n", "../file.zip", hex));
      Check(starryfish::update::NewerPreview("20261231", "20270101"));
      Check(starryfish::update::NewerPreview("20261226", "20261226.02"));
      Check(starryfish::update::NewerPreview("20261226.09", "20261226.10"));
      Check(starryfish::update::NewerPreview("20261226.99", "20261227"));
      Check(!starryfish::update::NewerPreview("20261226.02", "20261226"));
      Check(starryfish::update::ValidPreviewStamp("20240229.02"));
      for (const auto stamp : {"20260229", "20260431.02", "20261226.00", "20261226.01",
                               "20261226.2", "20261226-02", "20261226.2a", "20261226.100"})
        Check(!starryfish::update::ValidPreviewStamp(stamp));
      Check(!starryfish::update::NewerPreview("", "20270101") && !starryfish::update::NewerPreview("20270101", "20270101"));
      Check(!starryfish::update::NewerPreview("20270102", "20270101") && !starryfish::update::NewerPreview("20270101", "20271301"));
      using namespace starryfish::packet;
      Check(kHeader == 52 && kTag == 36 && kNonce == 24 && kIterations == 600000);
      Check(PasswordLength(12) && PasswordLength(256) && !PasswordLength(11) && !PasswordLength(257));
      const auto header = std::string(kMagic) + std::string(kHeader-kSalt, '\0');
      Check(ValidEnvelope(header+"x") && !ValidEnvelope(header) && !ValidEnvelope("X"+header));
      using namespace starryfish::settings;
      PaneState panes;
      panes.tarou_detached = true;
      panes.secondary_menu_width = 128;
      Check(DecodePaneState(EncodePaneState(panes)).tarou_detached);
      Check(DecodePaneState(EncodePaneState(panes)).secondary_menu_width == 128);
      Check(DecodeWindowState(EncodeWindowState({})).width == 1200);
    }
    {
      using namespace starryfish::model;
      double x = 0, y = 0;
      Check(GamePoint(1, 2, x, y) && x == 64 && y == 0 && GamePoint(853, 1979, x, y));
      Check(!GamePoint(854, 2, x, y) && !GamePoint(0, 2, x, y) && !GamePoint(863, 62, x, y));
      Check(Game.CssWidth() == 633 && Tarou.CssHeight() == 1281);
      Observation observation;
      observation.Publish(3, 2);
      Check(!observation.Consume(3, 1) && !observation.Consume(3, 2));
      observation.Publish(4, 5);
      Check(observation.Consume(4, 5) && !observation.Consume(4, 5));
    }
    using gbrowser::PageFeatures;
    Check(PageFeatures{}.Encode() == "11");
    for (const auto bits : {"00", "01", "10", "11"}) {
      auto flags = PageFeatures::Decode(bits);
      Check(flags && flags->Encode() == bits && flags->bookmarks == (bits[0] == '1') &&
            flags->translation == (bits[1] == '1'));
    }
    for (const auto bits : {"", "1", "011", "ab", "02", "10\n"}) Check(!PageFeatures::Decode(bits));
    gbrowser::checks::BookmarkContract();
    gbrowser::checks::CharacterShortcutsContract();
    gbrowser::checks::HelperTargetContract();
    gbrowser::checks::LoginResumeContract();
    gbrowser::checks::PaneGeometryContract();
    {
      using namespace gbrowser::panes;
      Anchor anchor;
      const gbrowser::panes::Rect screen{0, 0, 1920, 1080}, single{50, 20, 850, 820};
      const auto open = anchor.Open(single, screen, 796, 80);
      Check(open && open->to.x == 0 && open->to.width == 1572);
      Check(!anchor.Open(single, {0, 0, 1500, 1080}, 796, 80));
      anchor.Save(*open, screen);
      const auto split = SplitGame({0, 0, open->to.width - 54, 740}, 796, 80);
      Check(split.primary.width == 796 && split.secondary.width == 716 && split.clipped == 80);
      Check(SameBounds(anchor.Close(open->to, screen, 716).to, single));
      anchor.Invalidate();
      Check(anchor.Close(open->to, screen, 716).to.x == 722);
      DualTransition<ResizePlan> gate;
      Check(gate.Begin(*open) && !gate.Begin(*open) && !gate.CanCreate(true));
      const auto serial = gate.generation();
      Check(!gate.Commit(serial, [&](const auto&) { gate.Cancel(); return true; }));
      Check(!gate.Commit(serial, [](const auto&) { return true; }));
      Check(gate.Begin(*open) && gate.Commit(gate.generation(), [&](const auto&) {
        return !gate.CanCreate(true) && !gate.Begin(*open);
      }));
      Check(gate.CanCreate(true));
    }
    gbrowser::checks::ProxyContract();
    gbrowser::checks::SkillOverlayContract();
    const gbrowser::icon_tabs::Layout full(300, 32, 8), overlap(60, 32, 8);
    Check(full.Item(1).x == 36 && full.Item(0).width == 32);
    Check(overlap.Item(7).x + overlap.Item(7).width == 60);
    Check(overlap.Hit(31, 15) == 7);  // Right tab wins, even over selected tab.
    Check(overlap.Hit(60, 15) == -1);
    Check(gbrowser::icon_tabs::Layout(0, 0, 8).Hit(0, 0) == -1);
    for (size_t n = 1; n <= gbrowser::icon_tabs::kMaximum; ++n) {
      Check(CycleTab(0, n, true) == n - 1 && CycleTab(n - 1, n, false) == 0);
      for (size_t i = 0; i < n; ++i) Check(CycleTab(CycleTab(i, n, false), n, true) == i);
      Check(NeighborAfterClose(n, n) == n - 1 && NeighborAfterClose(0, n) == 0);
    }
    PageSearch search;
    Check(search.Accept(1, "文字") && !search.repeat());
    Check(search.Accept(1, "文字") && search.repeat());
    Check(search.Accept(2, "文字") && !search.repeat());
    search.End(1);
    Check(search.Accept(2, "文字") && search.repeat());
    search.End(2);
    Check(search.query() == "文字" && search.Accept(2, "文字") && !search.repeat());
    Check(search.Accept(2, "another") && !search.repeat());
    Check(!search.Accept(0, "invalid") && !search.Accept(2, "") && !search.Accept(2, std::string(4097, 'x')));
    Check(search.query() == "another");
    for (const auto& binding : kWindowBindings) {
      Check(MatchShortcut(binding.key, binding.primary, binding.shift, binding.alt) == binding.action);
      Check(MatchShortcut(binding.key, binding.primary, binding.shift, binding.alt, true) == Shortcut::None);
    }
    Check(MatchShortcut('R', true, true, false) == Shortcut::ReloadFresh);
    Check(MatchShortcut(0xbb, true, true, false) == Shortcut::ZoomIn);
    Check(MatchShortcut('W', true, false, true) == Shortcut::None);
    Check(SubmittedAddress(" localhost:8080/test ") == "https://localhost:8080/test");
    Check(!ProductVersion().empty());
    Check(EncodeSkillOverlay(true) == "ON\n" && EncodeSkillOverlay(false) == "OFF\n");
    for (bool enabled : {false, true}) Check(DecodeSkillOverlay(EncodeSkillOverlay(enabled)) == enabled);
    Check(!DecodeSkillOverlay("on\n") && !DecodeSkillOverlay("OFF") && !DecodeSkillOverlay("ON\nx"));
    for (bool hide : {false, true}) {
      const auto bytes = EncodeHiddenLoading(hide);
      Check(DecodeHiddenLoading(bytes) == hide);
      Check(!DecodeHiddenLoading(bytes + "x"));
      const auto script = LoadingDisplayScript(hide);
      Check(script.find("window !== window.top") != std::string::npos);
      Check(script.find("location.origin !== 'https://game.granbluefantasy.jp'") != std::string::npos);
      Check(script.substr(script.size() - (hide ? 7 : 8)) == (hide ? "(true);" : "(false);"));
    }
    Check(DecodeHiddenLoading("STARRYFISH-LOADING-1\nhidden\n") == true);
    Check(!DecodeHiddenLoading("") && !DecodeHiddenLoading("hidden\n"));
    const auto bootstrap = LoadingDisplayScript(std::nullopt);
    Check(bootstrap.substr(bootstrap.size() - 3) == "();");
    Check(SubmittedAddress("about:blank") == "about:blank");
    Check(SubmittedAddress("[::1]:4999") == "https://[::1]:4999");
    Check(SubmittedAddress(gbrowser::GbfHomeUrl()) == gbrowser::GbfHomeUrl());
    Check(SubmittedAddress(kReleasesUrl) == kReleasesUrl);
    for (const auto* bad : {"", " ", "javascript:alert(1)", "data:text/plain,x", "file:///tmp",
                            "https://localhost:abc", "https://[::1]:65536", "localhost:",
                            "https://a:b@host", "https://GBROWSER.invalid/", "chrome://settings", "x\\y"})
      Check(!SubmittedAddress(bad));
    Check(!SubmittedAddress(std::string(kMaxAddressBytes, 'x')));
    Check(gbrowser::CopyableGameRoute<char>(gbrowser::GbfHomeUrl()));
    Check(!gbrowser::CopyableGameRoute<char>(gbrowser::GbfHomeUrl() + '\0'));
    Check(!gbrowser::CopyableGameRoute<wchar_t>(L"https://game.granbluefantasy.jp.evil.invalid/#top"));
    Check(gbrowser::PlanGameCopy<char>("https://gbf.game.mbga.jp/#top", gbrowser::GbfHomeUrl()) ==
          gbrowser::GameCopy::Navigate);
    Check(gbrowser::PlanGameCopy<wchar_t>(L"https://gbf.game.mbga.jp/#top", L"https://gbf.game.mbga.jp/#top") ==
          gbrowser::GameCopy::Reload);
    gbrowser::cooldown::State cd;
    gbrowser::cooldown::Snapshot snapshot;
    Check(cd.Apply(cd.epoch(), 3, snapshot) && !cd.Apply(cd.epoch(), 2, snapshot));
    cd.Reset();
    Check(!cd.Apply(0, 4, snapshot));
    for (int width : {640, 800, 1280}) {
      for (bool two_rows : {false, true}) {
        const auto layout = Layout(width, 820, two_rows, 8);
        Check(layout.content.y == (two_rows ? 86 : 44));
        Check(layout.content.width == width - (two_rows ? 12 : 54));
        Check(layout.address.x + layout.address.width <= width);
        Check(layout.tabs.x + layout.tabs.width < layout.close.x);
      }
    }
    DocumentEpoch view(1, 7), other_profile(2, 7), other_view(1, 8);
    auto first = view.Navigate("frame-a", "https://game.granbluefantasy.jp");
    auto current = view.Navigate("frame-a", "https://game.granbluefantasy.jp");
    other_profile.Navigate("frame-a", "https://game.granbluefantasy.jp");
    other_profile.Navigate("frame-a", "https://game.granbluefantasy.jp");
    other_view.Navigate("frame-a", "https://game.granbluefantasy.jp");
    other_view.Navigate("frame-a", "https://game.granbluefantasy.jp");
    Check(!view.Current(first) && view.Current(current));
    Check(view.AllowsGameMessage(current, true, "https://game.granbluefantasy.jp"));
    Check(!view.AllowsGameMessage(current, false, "https://game.granbluefantasy.jp"));
    Check(!view.AllowsGameMessage(current, true, "https://game.granbluefantasy.jp.evil.test"));
    Check(!other_profile.Current(current) && !other_view.Current(current));
    auto untrusted = view.Navigate("frame-b", "https://example.invalid");
    Check(!view.AllowsGameMessage(untrusted, true, "https://game.granbluefantasy.jp"));
    view.Invalidate(); Check(!view.Current(untrusted));
    DocumentEpoch unbound_profile(0, 1), unbound_view(1, 0);
    Check(!unbound_profile.Current(unbound_profile.Navigate("frame-a", "https://game.granbluefantasy.jp")));
    Check(!unbound_view.Current(unbound_view.Navigate("frame-a", "https://game.granbluefantasy.jp")));
    Check(!view.Current(view.Navigate("", "https://game.granbluefantasy.jp")));
    std::cout << "PASS StarryFish " << ProductVersion() << " shared policy, shell and document boundaries\n";
    return 0;
  } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
