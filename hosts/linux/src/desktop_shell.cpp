#include "desktop_shell.h"
#include "platform_paths.h"
#include "cache_router.h"
#include "page_preferences.h"
#include "proxy_options.h"
#include "include/cef_request_context.h"
#include "shell_model.h"
#include "browser_policy.h"
#include "game_navigation.h"
#include "gbf_policy.h"
#include "dual_pane_model.h"
#include "bookmark_navigation_model.h"
#include "login_resume_model.h"
#include "login_client.h"
#include "game_ui.h"
#include "game_keys.h"
#include "cooldown_observer.h"
#include "capture_transport.h"
#include "include/views/cef_overlay_controller.h"
#include "cooldown_strip.h"
#include <map>
#include <memory>
#include <unistd.h>
#include "embedded_scripts.h"
#include "include/views/cef_display.h"
#include "include/cef_app.h"
#include "include/cef_color_ids.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/cef_parser.h"
#include "include/cef_menu_model.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_label_button.h"
#include "include/views/cef_menu_button.h"
#include "include/views/cef_textfield.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_helpers.h"

#include <algorithm>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

namespace starryfish::linux_host {
namespace {
enum Command { Reload = 1, Add, Minimize, Maximize, Close, Theme, Menu, Title,
               CloseTab, NextTab, PreviousTab, Address, LayoutOne, LayoutTwo,
               Light, Dark, Back, Forward, Home, Releases, Features, HideLoading,
               Dual, Sync, HideMoba, HideSecondary, Bookmarks, Translation, FindText, FindNext, FindPrevious,
               StopFind, Downloads, DownloadInfo, Cooldown, CaptureInfo, CaptureStop, CaptureClear,
               StartBounded, StartRolling, ProxyMenu, ProxyImport, ProxyStatus, CacheToggle, CacheInfo, CacheClear,
               GameMenu, KeyMaster, KeyDefaults, GroupGeneral, GroupCharacter, GroupSkill, GroupPotion,
               FirstProxy = 100, FirstDownload = 200, KeyToggle = 300, KeyBind = 330, KeyClear = 360,
               KeyItem = 390, FirstAccelerator = 500, FirstTab = 1000 };
namespace keys = gbrowser::characters;
constexpr const char* kActions[] = {
  "选择角色 1", "选择角色 2", "选择角色 3", "选择角色 4", "刷新", "战斗 Back", "Quick 召唤", "召唤石面板",
  "角色技能 1", "角色技能 2", "角色技能 3", "角色技能 4", "治疗药水", "群体回复药水", "Elixir",
  "回复道具", "攻击或取消攻击", "FC 和专用确认", "奥义发动或温存", "战斗 Menu", "活动药水 1", "活动药水 2", "活动药水 3"
};
static_assert(std::size(kActions) == keys::kCount);
std::string BindingName(unsigned key) {
  if (!key) return "未绑定";
  if (key == 0x1b) return "Esc";
  if (key == 0xc0) return "`";
  if (key >= 0x70 && key <= 0x87) return "F" + std::to_string(key - 0x6f);
  if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return std::string(1, static_cast<char>(key));
  return "键 " + std::to_string(key);
}
CefRefPtr<CefValue> NativeProxy(const ProxyOption& option) {
  auto dict = CefDictionaryValue::Create();
  dict->SetString("mode", option.mode);
  if (option.mode == "pac_script") {
    dict->SetString("pac_url", option.endpoint);
    dict->SetBool("pac_mandatory", true);
  } else if (option.mode == "fixed_servers") {
    dict->SetString("server", option.endpoint);
    if (!option.bypass.empty()) dict->SetString("bypass_list", option.bypass);
  }
  auto value = CefValue::Create();
  value->SetDictionary(dict);
  return value;
}
bool WriteProxy(const ProxyOption& option) {
  auto context = CefRequestContext::GetGlobalContext();
  CefString error;
  return context && context->CanSetPreference("proxy") &&
         context->SetPreference("proxy", NativeProxy(option), error);
}
bool MatchesProxy(const ProxyOption& option) {
  auto context = CefRequestContext::GetGlobalContext();
  auto observed = context ? context->GetPreference("proxy") : nullptr;
  return observed && observed->IsEqual(NativeProxy(option));
}

int WindowCommand(starryfish::browser::Shortcut action) {
  using starryfish::browser::Shortcut;
  switch (action) {
    case Shortcut::Address: return Address;
    case Shortcut::NewTab: return Add;
    case Shortcut::CloseTab: return CloseTab;
    case Shortcut::NextTab: return NextTab;
    case Shortcut::PreviousTab: return PreviousTab;
    case Shortcut::Back: return Back;
    case Shortcut::Forward: return Forward;
    case Shortcut::Reload: return Reload;
    default: return 0;
  }
}
CefRect Bounds(const shell::Rect& r) { return {r.x, r.y, r.width, r.height}; }
bool WebUrl(const std::string& value) {
  CefURLParts parts;
  if (value.size() > starryfish::browser::kMaxAddressBytes || !CefParseURL(value, parts)) return false;
  const auto scheme = CefString(&parts.scheme).ToString();
  return (scheme == "https" || scheme == "http") && parts.host.length > 0 &&
         parts.username.length == 0 && parts.password.length == 0;
}
std::optional<std::string> AddressInput(std::string text) {
  // Keep CEF's existing support for internationalized hosts and paths.
  // Only the canonical HTTP(S) address enters the common submission policy.
  if (text.size() > starryfish::browser::kMaxAddressBytes) return {};
  if (std::any_of(text.begin(), text.end(), [](unsigned char ch) { return ch >= 0x80; })) {
    if (std::any_of(text.begin(), text.end(), [](unsigned char ch) {
          return ch < 0x20 || ch == 0x7f || ch == '\\';
        })) return {};
    if (text.find("://") == std::string::npos) text.insert(0, "https://");
    CefURLParts parts;
    if (!CefParseURL(text, parts) || parts.username.length || parts.password.length) return {};
    text = CefString(&parts.spec).ToString();
  }
  return starryfish::browser::SubmittedAddress(text);
}
std::string Origin(const std::string& value) {
  CefURLParts parts;
  if (!CefParseURL(value, parts)) return {};
  auto result = CefString(&parts.origin).ToString();
  if (!result.empty() && result.back() == '/') result.pop_back();
  return result;
}

class ViewDelegate final : public CefBrowserViewDelegate {
 public:
  cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
 private:
  IMPLEMENT_REFCOUNTING(ViewDelegate);
};

class ImageResult final : public CefDownloadImageCallback {
 public:
  explicit ImageResult(std::function<void(CefRefPtr<CefImage>)> complete)
      : complete_(std::move(complete)) {}
  void OnDownloadImageFinished(const CefString&, int status, CefRefPtr<CefImage> image) override {
    if (image && (status == 0 || status == 200) && image->GetWidth() <= 32 && image->GetHeight() <= 32)
      complete_(image);
  }
 private:
  std::function<void(CefRefPtr<CefImage>)> complete_;
  IMPLEMENT_REFCOUNTING(ImageResult);
};

class ShellWindow final : public DesktopShell, public CefWindowDelegate,
                          public CefMenuButtonDelegate, public CefTextfieldDelegate,
                          public CefMenuModelDelegate {
 public:
  ShellWindow(CefRefPtr<CefClient> client, std::string initial, std::filesystem::path config,
              const std::filesystem::path& cache_path, std::shared_ptr<CacheRouter> router)
      : client_(client), initial_(std::move(initial)), config_(std::move(config)), router_(std::move(router)) {
    LoadAppearance();
    LoadDisplay();
    LoadFeatures();
    try {
      if (auto saved = ReadPrivateFile(config_, "game-keys.state", 256)) bindings_ = keys::Decode(*saved);
    } catch (...) { keys_writable_ = false; }
    if (initial_ != gbrowser::GbfHomeUrl()) return;
    try {
      auto setting = ReadPrivateFile(config_, "cache.state", 64);
      if (setting && *setting != "STARRYFISH-CACHE-ON\n" && *setting != "STARRYFISH-CACHE-OFF\n")
        throw std::runtime_error("Invalid cache option");
      cache_ = cache::Service::Create(CacheDirectory::CreateUnder(cache_path, "PublicStatic-v1"));
      cache_->Enable(!setting || *setting == "STARRYFISH-CACHE-ON\n");
      router_->Start(cache_);
    } catch (...) { std::cerr << "Static cache unavailable\n"; }
  }

  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    window_ = window;
    window_->SetTitle("StarryFish Linux");
    content_ = CefPanel::CreatePanel(nullptr);
    window_->AddChildView(content_);
    left_ = CefPanel::CreatePanel(nullptr);
    left_->SetVisible(false);
    window_->AddChildView(left_);
    address_ = CefTextfield::CreateTextfield(this);
    address_->SetAccessibleName("网址"); address_->SetPlaceholderText("输入网址");
    address_->SetFontList("sans-serif, 14px");
    window_->AddChildView(address_);
    Button(Reload, "↻", "刷新当前标签 (F5)"); Button(Add, "+", "新建标签 (Ctrl+T)");
    Button(Minimize, "−", "最小化"); Button(Maximize, "□", "最大化／还原");
    Button(Close, "×", "关闭窗口"); Button(Theme, "◐", "切换天蓝／群青主题");
    Button(Title, "StarryFish", "StarryFish")->SetEnabled(false);
    menu_ = CefMenuButton::CreateMenuButton(this, "⋯"); menu_->SetID(Menu);
    menu_->SetTooltipText("菜单"); menu_->SetAccessibleName("菜单");
    window_->AddChildView(menu_);
    // CEF requires unique IDs, including F5 and Ctrl+R for the same command.
    int id = FirstAccelerator;
    for (const auto& key : starryfish::browser::kWindowBindings) {
      window_->SetAccelerator(id++, key.key, key.shift, key.primary, key.alt, key.key != 0x74);
    }
    window_->SetAccelerator(Menu, 'F', false, false, true, true);
    window_->SetAccelerator(FindText, 'F', false, true, false, true);
    window_->SetAccelerator(FindNext, 0x72, false, false, false, true);
    window_->SetAccelerator(FindPrevious, 0x72, true, false, false, true);
    window_->SetAccelerator(StopFind, 0x1b, false, false, false, false);
    if (initial_ == gbrowser::GbfHomeUrl()) {
      proxy_.emplace(config_, kProxyPresets);
      held_home_ = !proxy_->Restore(WriteProxy, MatchesProxy);
      UpdateNetwork();
      if (held_home_) window_->SetTitle("StarryFish · 请在菜单中确认代理");
    }
    AddTab(held_home_ ? "about:blank" : initial_);
    ApplyTheme(); Place(); window_->Show();
    if (initial_ == gbrowser::GbfHomeUrl()) {
      try {
        server_ = std::make_unique<posix::CaptureServer>([this](const auto& command) {
          return capture::CaptureCommand(capture_, command);
        });
      } catch (const std::exception&) { std::cerr << "Capture endpoint unavailable\n"; }
    }
    ScheduleMeasurements();
    SchedulePointer();
    if (auto browser = CurrentBrowser()) browser->GetHost()->SetFocus(true);
  }

  void OnWindowDestroyed(CefRefPtr<CefWindow>) override {
    CancelKeys();
    CancelProbe();
    if (login_) login_->Invalidate();
    server_.reset();
    strip_.Detach();
    ForEachView([](auto& tab) {
      if (tab.ui) tab.ui->Detach();
      if (tab.cooldown) tab.cooldown->Detach();
    });
    secondary_.reset(); left_ = nullptr;
    window_ = nullptr; content_ = nullptr; address_ = nullptr; menu_ = nullptr;
    buttons_.clear(); tabs_.clear(); client_ = nullptr;
    CefQuitMessageLoop();
  }
  bool CanClose(CefRefPtr<CefWindow>) override {
    if (tabs_.empty() && !secondary_ && !login_) {
      if (!cache_ || cache_->Shutdown()) return true;
      CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<ShellWindow> self) {
        self->FinishClose();
      }, CefRefPtr<ShellWindow>(this)), 30);
      return false;
    }
    CancelKeys();
    if (cache_) cache_->Network(false);
    closing_window_ = true;
    std::vector<CefRefPtr<CefBrowser>> browsers;
    CancelProbe();
    if (login_ && login_->browser()) browsers.push_back(login_->browser());
    ForEachView([&](auto& tab) {
      if (auto browser = tab.browser) browsers.push_back(browser);
      else tab.close_pending = true;
    });
    for (const auto& browser : browsers) browser->GetHost()->TryCloseBrowser();
    return false;  // Keep the window and profile alive through OnBeforeClose.
  }
  void DialogClosed() override {
    closing_window_ = false;
    UpdateNetwork();
    if (secondary_ && !secondary_->tearing_down) secondary_->close_pending = false;
  }
  bool IsFrameless(CefRefPtr<CefWindow>) override { return true; }
  CefSize GetPreferredSize(CefRefPtr<CefView> view) override {
    return view->AsPanel() && view->AsPanel()->AsWindow() ? CefSize(1100, 820) : CefSize();
  }
  CefSize GetMinimumSize(CefRefPtr<CefView> view) override {
    return view->AsPanel() && view->AsPanel()->AsWindow() ? CefSize(640, 360) : CefSize();
  }
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
  void OnWindowActivationChanged(CefRefPtr<CefWindow>, bool active) override {
    if (!active) { CancelKeys(); StopBinding(); }
  }
  void OnWindowBoundsChanged(CefRefPtr<CefWindow>, const CefRect&) override {
    CancelKeys();
    if (transition_.active()) return;
    if (secondary_ && !gbrowser::panes::SameBounds(outer_after_, Outer())) anchor_.Invalidate();
    Place();
  }
  void OnLayoutChanged(CefRefPtr<CefView> view, const CefRect&) override {
    if (window_ && view->IsSame(window_)) Place();
  }
  void OnThemeColorsChanged(CefRefPtr<CefWindow>, bool) override { ApplyTheme(false); }
  void OnThemeChanged(CefRefPtr<CefView>) override { ApplyTheme(false); }

  void OnButtonPressed(CefRefPtr<CefButton> button) override { Perform(button->GetID()); }
  bool OnAccelerator(CefRefPtr<CefWindow>, int id) override {
    if (id == StopFind && !finding_) return false;
    if (id == Menu || (id >= FindText && id <= StopFind)) { Perform(id); return true; }
    const auto& bindings = starryfish::browser::kWindowBindings;
    if (id < FirstAccelerator || id - FirstAccelerator >= static_cast<int>(std::size(bindings))) return false;
    const int command = WindowCommand(bindings[id - FirstAccelerator].action);
    if (!command) return false;
    Perform(command);
    return true;
  }
  bool OnKeyEvent(CefRefPtr<CefTextfield> field, const CefKeyEvent& event) override {
    if (editing_ >= 0) {
      if (event.type == KEYEVENT_RAWKEYDOWN) BindKey(event);
      return true;
    }
    if (event.type != KEYEVENT_RAWKEYDOWN || event.windows_key_code != 13 ||
        (event.modifiers & (EVENTFLAG_CONTROL_DOWN | EVENTFLAG_ALT_DOWN | EVENTFLAG_COMMAND_DOWN))) return false;
    if (finding_) {
      Search(!(event.modifiers & EVENTFLAG_SHIFT_DOWN));
      return true;
    }
    const auto url = AddressInput(field->GetText().ToString());
    if (url && (*url == "about:blank" || WebUrl(*url))) {
      if (auto browser = CurrentBrowser()) {
        browser->GetMainFrame()->LoadURL(*url); browser->GetHost()->SetFocus(true);
      }
    } else {
      field->SetAccessibleName("网址无效：仅支持 HTTP、HTTPS 和 about:blank");
    }
    return true;
  }
  void OnMenuButtonPressed(CefRefPtr<CefMenuButton> button, const CefPoint& point,
                            CefRefPtr<CefMenuButtonPressedLock>) override {
    CancelKeys();
    auto menu = CefMenuModel::CreateMenuModel(this);
    menu->AddItem(Home, "打开 GBF 主页");
    menu->AddItem(Back, "后退"); menu->AddItem(Forward, "前进"); menu->AddItem(Reload, "刷新");
    if (auto browser = CurrentBrowser()) {
      const auto frame = browser->GetMainFrame();
      const bool game = frame && gbrowser::CopyableGameRoute<char>(frame->GetURL().ToString());
      menu->SetEnabled(Back, game || browser->CanGoBack());
      menu->SetEnabled(Forward, game || browser->CanGoForward());
    }
    if (proxy_) if (auto proxies = menu->AddSubMenu(ProxyMenu, proxy_->uncertain() ? "代理 · 需要确认" : "代理")) {
      const int current = proxy_->Current(MatchesProxy);
      const bool enabled = !login_ && !closing_window_ && proxy_->writable();
      for (size_t i = 0; i < proxy_->items().size(); ++i) {
        const auto& p = proxy_->items()[i];
        const auto label = i == 0 ? "系统代理" : i == 1 ? "直连" :
                           (i < 4 ? "" : std::string("导入 · ")) + p.name +
                           (p.mode == "fixed_servers" ? "（固定）" : "（PAC）");
        const auto action = FirstProxy + static_cast<int>(i);
        proxies->AddRadioItem(action, label, 4);
        proxies->SetChecked(action, current == static_cast<int>(i));
        proxies->SetEnabled(action, enabled);
      }
      proxies->AddSeparator();
      proxies->AddItem(ProxyImport, "从配置目录读取 zeroomega-options.json");
      proxies->SetEnabled(ProxyImport, enabled);
      proxies->AddItem(ProxyStatus, !proxy_->writable() ? "配置不可读，已保留原文件" :
          import_failed_ ? "导入失败，原配置未改动" :
          current < 0 ? "当前代理未经核对" : "已核对浏览器代理设置");
      proxies->SetEnabled(ProxyStatus, false);
    }
    if (auto downloads = menu->AddSubMenu(Downloads, "下载")) {
      downloads->AddItem(DownloadInfo, "本次已完成 " + std::to_string(completed_) + " 项");
      downloads->SetEnabled(DownloadInfo, false);
      download_menu_.clear();
      for (const auto& [id, download] : downloads_) {
        if (download_menu_.size() >= 100) break;
        const int action = FirstDownload + static_cast<int>(download_menu_.size());
        download_menu_[action] = id;
        auto progress = download.percent < 0 ? "下载中" : std::to_string(download.percent) + "%";
        downloads->AddItem(action, "取消 #" + std::to_string(id) + " · " + progress);
      }
    }
    menu->AddItem(FindText, "在页面中查找 (Ctrl+F)");
    if (auto shortcuts = menu->AddSubMenu(GameMenu, "游戏快捷键")) {
      shortcuts->AddCheckItem(KeyMaster, !keys_writable_ ? "配置异常，保留原文件" :
          pointer_.available() ? "启用游戏快捷键" : "XTest 不可用");
      shortcuts->SetEnabled(KeyMaster, pointer_.available() && keys_writable_);
      shortcuts->SetChecked(KeyMaster, bindings_.master && pointer_.available());
      const auto group = [&](int command, const char* title, std::initializer_list<int> slots) {
        auto entries = shortcuts->AddSubMenu(command, title);
        if (!entries) return;
        for (int slot : slots) {
          auto actions = entries->AddSubMenu(KeyItem + slot, std::string(kActions[slot]) + " · " +
              (bindings_.enabled[slot] ? BindingName(bindings_[slot]) : "已关闭"));
          entries->SetEnabled(KeyItem + slot, keys_writable_);
          if (!actions) continue;
          actions->AddCheckItem(KeyToggle + slot, "启用");
          actions->SetChecked(KeyToggle + slot, bindings_.enabled[slot]);
          actions->AddItem(KeyBind + slot, "更改按键…");
          actions->AddItem(KeyClear + slot, "清除绑定");
        }
      };
      group(GroupGeneral, "通用操作", {4,5,6,7,15,16,17,18,19});
      group(GroupCharacter, "角色选择", {0,1,2,3});
      group(GroupSkill, "角色技能", {8,9,10,11});
      group(GroupPotion, "回复道具", {12,13,14,20,21,22});
      shortcuts->AddItem(KeyDefaults, "恢复默认并关闭总开关");
      shortcuts->SetEnabled(KeyDefaults, keys_writable_);
    }
    menu->AddCheckItem(Dual, "双窗显示");
    menu->SetChecked(Dual, secondary_.has_value());
    menu->SetEnabled(Dual, !transition_.active() && (!secondary_ || !secondary_->close_pending));
    menu->AddItem(Sync, "← 同步当前游戏到副窗");
    menu->SetEnabled(Sync, secondary_ && secondary_->browser && !secondary_->close_pending);
    if (auto features = menu->AddSubMenu(Features, "功能")) {
      features->AddCheckItem(HideLoading, "隐藏GBF加载小人和文字");
      features->SetChecked(HideLoading, hide_loading_);
      features->SetEnabled(HideLoading, display_writable_);
      const auto add = [&](Command action, const char* label, bool enabled) {
        features->AddCheckItem(action, label);
        features->SetChecked(action, enabled);
        features->SetEnabled(action, features_writable_);
      };
      add(HideMoba, "隐藏左侧 Moba 栏", options_.moba);
      add(HideSecondary, "隐藏副窗口右侧菜单并收窄", options_.menu);
      add(Bookmarks, "GBF 书签", options_.bookmarks);
      add(Translation, "GBF 汉化", options_.translation);
      features->AddSeparator();
      features->AddCheckItem(CacheToggle, "缓存公开 GBF 静态资源（直连）");
      features->SetEnabled(CacheToggle, cache_ != nullptr);
      features->SetChecked(CacheToggle, cache_ && cache_->enabled());
      const auto stats = cache_ ? cache_->stats() : cache::WorkerStats{};
      const auto info = !cache_ || !stats.available ? "缓存未就绪" :
                        !proxy_ || proxy_->Current(MatchesProxy) != 1 ? "等待确认直连模式" :
                        "命中 " + std::to_string(cache_->hits()) + " 次 · " +
                        std::to_string(stats.files) + " 个文件 · " + std::to_string(stats.bytes / 1048576) + " MiB";
      features->AddItem(CacheInfo, info);
      features->SetEnabled(CacheInfo, false);
      features->AddItem(CacheClear, "清空静态缓存");
      features->SetEnabled(CacheClear, cache_ && stats.available);
      features->AddSeparator();
      features->AddCheckItem(Cooldown, "技能 CD 悬浮条");
      features->SetChecked(Cooldown, skill_);
      auto state = capture_.Current();
      const auto endpoint = server_ ? " · PID " + std::to_string(getpid()) : " · IPC 不可用";
      features->AddItem(CaptureInfo, "网络抓取（MCP）" + endpoint + " · " + std::to_string(state.record_count) + " 条");
      features->SetEnabled(CaptureInfo, false);
      features->AddItem(StartBounded, "抓取 2 分钟");
      features->AddItem(StartRolling, "滚动抓取 · 保留最近 10 分钟");
      features->AddItem(CaptureStop, "停止网络抓取");
      features->AddItem(CaptureClear, "清除网络抓取记录");
      const bool running = !capture_.Active().empty();
      features->SetEnabled(StartBounded, !running);
      features->SetEnabled(StartRolling, !running);
      features->SetEnabled(CaptureStop, running);
      features->SetEnabled(CaptureClear, !state.capture_id.empty());
    }
    menu->AddSeparator();
    menu->AddRadioItem(LayoutOne, "布局 1 · 右侧功能栏", 1);
    menu->AddRadioItem(LayoutTwo, "布局 2 · 双排顶部", 1);
    menu->SetChecked(two_rows_ ? LayoutTwo : LayoutOne, true);
    menu->AddRadioItem(Light, "浅色天蓝", 2); menu->AddRadioItem(Dark, "深色群青", 2);
    menu->SetChecked(dark_ ? Dark : Light, true);
    menu->AddSeparator(); menu->AddItem(Add, "新建标签"); menu->AddItem(CloseTab, "关闭当前标签");
    menu->SetEnabled(CloseTab, active_ != 1);
    menu->AddItem(Releases, "查看版本更新（当前 " + starryfish::browser::ProductVersion() + "）");
    menu->SetEnabled(Add, tabs_.size() < starryfish::browser::kCompactTabLimit);
    menu->SetEnabled(Releases, tabs_.size() < starryfish::browser::kCompactTabLimit);
    menu->AddItem(Close, "退出");
    button->ShowMenu(menu, point, CEF_MENU_ANCHOR_TOPRIGHT);
  }
  void ExecuteCommand(CefRefPtr<CefMenuModel>, int command, cef_event_flags_t) override { Perform(command); }

  void Download(CefRefPtr<CefDownloadItem> item, CefRefPtr<CefDownloadItemCallback> callback) override {
    const auto id = item->GetId();
    if (item->IsInProgress()) {
      if (closing_window_ || (!downloads_.count(id) && downloads_.size() >= 100)) { callback->Cancel(); return; }
      downloads_[id] = {item->GetPercentComplete(), callback};
    } else {
      if (downloads_.erase(id) && item->IsComplete()) ++completed_;
    }
  }
  bool Popup(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int popup,
             const std::string& target, const std::string& name, bool gesture, CefRefPtr<CefClient>& client) override {
    auto* tab = Find(browser);
    if (!tab || !window_ || closing_window_ || !gesture || !frame || !frame->IsMain() || !frame->IsValid() ||
        (tab->button && tab->id != active_) || !GameFrame(*tab) ||
        frame->GetIdentifier() != tab->ticket.main_frame) return true;
    const auto url = frame->GetURL().ToString();
    const auto mode = gbrowser::RunMode::GbfOpenNetwork;
    if (gbrowser::bookmark::IsWindowName<char>(name)) {
      if (options_.bookmarks && tab->button && gbrowser::bookmark::IsNavigation(mode, url, target, gesture, true) &&
          WebUrl(target)) {
        CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellWindow> self, CefRefPtr<CefBrowser> opener,
                                             shell::DocumentTicket ticket, std::string destination) {
          if (!self->window_ || !self->options_.bookmarks) return;
          auto* source = self->Find(opener);
          if (source && source->id == self->active_ && source->epoch.Current(ticket) && self->GameFrame(*source))
            self->AddTab(destination);
        }, CefRefPtr<ShellWindow>(this), browser, tab->ticket, target));
      }
      return true;
    }
    if (login_ || attempt_ == UINT64_MAX || !gbrowser::IsGbfLoginPopup(mode, url, target, gesture)) return true;
    CancelProbe();
    login_opener_ = browser->GetIdentifier();
    login_popup_ = popup;
    const Intent intent{browser, tab->ticket, ++attempt_, url};
    cef::LoginCallbacks callbacks;
    callbacks.source_current = [self = CefRefPtr<ShellWindow>(this), intent] { return self->Current(intent); };
    callbacks.created = [self = CefRefPtr<ShellWindow>(this), intent](auto child, bool valid) {
      if (valid && !self->Current(intent)) child->GetHost()->CloseBrowser(true);
    };
    callbacks.closed = [self = CefRefPtr<ShellWindow>(this), intent](auto, bool resume) {
      if (intent.attempt != self->attempt_) return;
      self->login_ = nullptr;
      self->login_popup_ = -1;
      if (resume && !self->closing_window_) {
        CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<ShellWindow> owner, Intent origin) {
          owner->ResumeLogin(origin);
        }, self, intent), 750);
      }
      self->FinishClose();
    };
    login_ = new cef::LoginClient(browser, target, std::move(callbacks));
    client = login_;
    return false;  // CEF retains the real opener and request context.
  }
  void PopupAborted(int opener, int popup) override {
    if (login_ && !login_->browser() && login_popup_ == popup && login_opener_ == opener) {
      login_->Invalidate();
      login_ = nullptr;
      login_popup_ = -1;
      FinishClose();
    }
  }
  void BrowserCreated(CefRefPtr<CefBrowser> browser) override {
    if (auto* tab = Find(browser)) {
      tab->browser = browser;
      tab->ui = new cef::GameUi(browser, [self = CefRefPtr<ShellWindow>(this), id = tab->id](auto geometry) {
        self->Measured(id, geometry);
      });
      if (tab->close_pending || closing_window_) browser->GetHost()->CloseBrowser(false);
      else if (tab->id == active_) tab->view->RequestFocus();
    }
  }
  bool BrowserReadyToClose(CefRefPtr<CefBrowser> browser) override {
    auto* tab = Find(browser);
    if (!tab) return false;
    if (!tab->tearing_down) {
      tab->tearing_down = true;
      router_->Remove(browser->GetIdentifier());
      // Detach only this browser view after its unload approval. Returning true
      // prevents CEF from closing the entire tabbed top-level window.
      CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellWindow> self, CefRefPtr<CefBrowser> target) {
        if (auto* item = self->Find(target); item && item->view) {
          (item->button ? self->content_ : self->left_)->RemoveChildView(item->view);
          item->view = nullptr;
        }
      }, CefRefPtr<ShellWindow>(this), browser));
    }
    return true;
  }
  void BrowserClosed(CefRefPtr<CefBrowser> browser) override {
    if (key_browser_ == browser->GetIdentifier()) CancelKeys();
    router_->Remove(browser->GetIdentifier());
    auto* tab = Find(browser);
    if (!tab) return;
    if (tab->ui) tab->ui->Detach();
    if (tab->cooldown) tab->cooldown->Detach();
    tab->epoch.Invalidate();
    if (login_opener_ == browser->GetIdentifier()) {
      CancelProbe();
      if (login_ && login_->browser()) {
        login_->Invalidate();
        login_->browser()->GetHost()->CloseBrowser(false);
      } else PopupAborted(login_opener_, login_popup_);
    }
    if (!tab->button) {
      if (tab->view) left_->RemoveChildView(tab->view);
      secondary_.reset();
      watch_left_ = false;
      RenderStrip();
      Collapse();
      FinishClose();
      return;
    }
    const auto id = tab->id;
    const auto position = static_cast<size_t>(tab - tabs_.data());
    if (tab->view) content_->RemoveChildView(tab->view);
    window_->RemoveChildView(tab->button);
    std::erase_if(tabs_, [id](const Tab& item) { return item.id == id; });
    if (tabs_.empty()) { FinishClose(); return; }
    if (active_ == id) active_ = tabs_[starryfish::browser::NeighborAfterClose(position, tabs_.size())].id;
    Select(active_); Place();
  }
  void TitleChanged(CefRefPtr<CefBrowser> browser, const CefString& title) override {
    if (auto* tab = Find(browser); tab && tab->button) {
      tab->title = title.ToString().substr(0, 1024);
      tab->button->SetTooltipText(tab->title); tab->button->SetAccessibleName(tab->title);
      if (tab->id == active_ && window_) window_->SetTitle("StarryFish — " + tab->title);
    }
  }
  void AddressChanged(CefRefPtr<CefBrowser> browser, const CefString& url) override {
    auto* tab = Find(browser);
    if (!tab) return;
    router_->Update(browser->GetIdentifier(), GameFrame(*tab) && gbrowser::cache::GameDocument(url.ToString()));
    const auto route = gbrowser::cooldown::BattleRoute(url.ToString());
    if (tab->route != route) {
      tab->route = route;
      if (tab->cooldown) tab->cooldown->Reset();
    }
    if (tab->id == active_ && address_ && !finding_ && editing_ < 0) {
      address_->SetText(url.ToString().starts_with("data:") ? "about:blank" : url);
      address_->SetAccessibleName("网址");
    }
  }
  void NavigationStarted(CefRefPtr<CefBrowser> browser) override {
    if (auto* tab = Find(browser)) {
      const auto frame = browser->GetMainFrame();
      if (!frame || !frame->IsMain() || !frame->IsValid()) return;
      tab->loaded = false;
      tab->ticket = tab->epoch.Navigate(frame->GetIdentifier(), Origin(frame->GetURL()));
      router_->Update(browser->GetIdentifier(), GameFrame(*tab) && gbrowser::cache::GameDocument(frame->GetURL()), true);
      if (tab->ui) tab->ui->Reset();
      tab->inset = 0;
      tab->route = gbrowser::cooldown::BattleRoute(frame->GetURL());
      ConfigureObserver(*tab);
      Place();
      ApplyPage(*tab, false);
      if (!tab->button) return;
      tab->button->SetImage(CEF_BUTTON_STATE_NORMAL, nullptr); tab->button->SetText("◇");
    }
  }
  void MainResponse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int status) override {
    auto* tab = Find(browser);
    if (!tab || closing_window_ || status < 200 || status >= 300 || !frame->IsValid()) return;
    const auto current = GameFrame(*tab);
    if (!current || frame->GetIdentifier() != tab->ticket.main_frame || frame->GetURL() != current->GetURL()) return;
    tab->loaded = true;
    ApplyPage(*tab, true);
    if (!browser->IsLoading()) NavigationFinished(browser);
  }
  void NavigationFinished(CefRefPtr<CefBrowser> browser) override {
    auto* tab = Find(browser);
    if (!tab || !tab->loaded || !GameFrame(*tab)) return;
    if (tab->id == 1 && restore_dual_ && !secondary_ && !closing_window_ &&
        gbrowser::CopyableGameRoute<char>(browser->GetMainFrame()->GetURL().ToString())) {
      restore_dual_ = false;
      OpenDual();
    }
  }
  bool AllowNavigation(CefRefPtr<CefBrowser> browser, const std::string& url) override {
    if (proxy_ && proxy_->uncertain() && url != "about:blank") return false;
    const bool allowed = WebUrl(url) || url == "about:blank" || url == initial_;
    if (allowed) if (auto* tab = Find(browser)) {
      if (key_browser_ == browser->GetIdentifier()) CancelKeys();
      router_->Remove(browser->GetIdentifier());
      tab->epoch.Invalidate();
      if (tab->cooldown) { tab->cooldown->Detach(); tab->cooldown = nullptr; }
      if (tab->ui) tab->ui->Reset();
      if (browser->GetIdentifier() == login_opener_) {
        CancelProbe();
        if (login_) login_->SourceNavigation();
      }
    }
    return allowed;
  }
  void FaviconChanged(CefRefPtr<CefBrowser> browser, const std::vector<CefString>& urls) override {
    auto* tab = Find(browser);
    if (!tab || !tab->button || urls.empty() || !WebUrl(urls.front())) return;
    const auto id = tab->id; const auto ticket = tab->ticket;
    browser->GetHost()->DownloadImage(urls.front(), true, 16, false,
        new ImageResult([self = CefRefPtr<ShellWindow>(this), id, ticket](CefRefPtr<CefImage> image) {
          if (!self->window_) return;
          for (auto& item : self->tabs_) if (item.id == id && item.epoch.Current(ticket)) {
            item.button->SetText(""); item.button->SetImage(CEF_BUTTON_STATE_NORMAL, image);
          }
        }));
  }

 private:
  struct Tab {
    int id;
    CefRefPtr<CefBrowserView> view;
    CefRefPtr<CefLabelButton> button;
    shell::DocumentEpoch epoch;
    shell::DocumentTicket ticket;
    std::string title;
    bool close_pending = false;
    bool tearing_down = false;
    bool loaded = false;
    CefRefPtr<CefBrowser> browser = nullptr;
    CefRefPtr<cef::GameUi> ui = nullptr;
    int inset = 0;
    CefRefPtr<cef::CooldownObserver> cooldown = nullptr;
    std::string route{};
  };
  CefRefPtr<CefLabelButton> Button(int id, const char* text, const char* tooltip) {
    auto button = CefLabelButton::CreateLabelButton(this, text);
    button->SetID(id); button->SetTooltipText(tooltip); button->SetAccessibleName(tooltip);
    button->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
    button->SetFontList("sans-serif, 16px"); button->SetInkDropEnabled(true);
    window_->AddChildView(button); buttons_.push_back(button); return button;
  }
  template<class Fn> void ForEachView(Fn apply) {
    for (auto& tab : tabs_) apply(tab);
    if (secondary_) apply(*secondary_);
  }
  Tab* Find(CefRefPtr<CefBrowser> browser) {
    const auto view = CefBrowserView::GetForBrowser(browser);
    if (secondary_ && ((secondary_->browser && secondary_->browser->IsSame(browser)) ||
        (view && secondary_->view && secondary_->view->IsSame(view)))) return &*secondary_;
    for (auto& tab : tabs_)
      if ((tab.browser && tab.browser->IsSame(browser)) ||
          (view && tab.view && tab.view->IsSame(view))) return &tab;
    return nullptr;
  }
  CefRefPtr<CefBrowser> CurrentBrowser() {
    for (auto& tab : tabs_) if (tab.id == active_) return tab.browser;
    return nullptr;
  }
  void AddTab(const std::string& url) {
    if (!window_ || tabs_.size() >= starryfish::browser::kCompactTabLimit || closing_window_ ||
        next_id_ > std::numeric_limits<int>::max() - FirstTab) return;
    const int id = next_id_;
    auto button = CefLabelButton::CreateLabelButton(this, "◇");
    button->SetID(FirstTab + id); button->SetTooltipText(id == 1 ? "GBF · 固定标签" : "新标签");
    button->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER); button->SetFontList("sans-serif, 16px");
    button->SetMinimumSize({0, 0});
    CefBrowserSettings settings;
    auto view = CefBrowserView::CreateBrowserView(client_, url, settings, nullptr, nullptr, new ViewDelegate());
    if (!view) return;
    ++next_id_;
    tabs_.push_back({id, view, button, shell::DocumentEpoch(1, static_cast<uint64_t>(id)), {}, "新标签"});
    window_->AddChildView(button); content_->AddChildView(view);
    Select(id); Place();
  }
  void Select(int id) {
    CancelKeys();
    StopBinding();
    if (finding_) StopSearch();
    active_ = id;
    watch_left_ = false;
    RenderStrip();
    for (auto& tab : tabs_) {
      if (tab.view) tab.view->SetVisible(tab.id == active_);
      if (tab.id == active_) {
        window_->SetTitle("StarryFish — " + tab.title);
        if (auto browser = tab.browser) {
          AddressChanged(browser, browser->GetMainFrame()->GetURL());
          if (tab.view) tab.view->RequestFocus();
        }
      }
    }
    ApplyTheme();
  }
  void UpdateNetwork() {
    // Do not replay cached resources across proxies or after a lost write.
    if (cache_) cache_->Network(!closing_window_ && proxy_ && proxy_->Current(MatchesProxy) == 1);
  }
  void Perform(int command) {
    if (!window_) return;
    CancelKeys();
    StopBinding();
    if (command == KeyMaster || command == KeyDefaults || (command >= KeyToggle && command < KeyItem)) {
      if (!keys_writable_) return;
      auto next = bindings_;
      if (command == KeyMaster) next.master = !next.master;
      else if (command == KeyDefaults) next = keys::Defaults();
      else {
        const auto slot = static_cast<size_t>((command - KeyToggle) % 30);
        if (slot >= keys::kCount) return;
        if (command < KeyBind) next.enabled[slot] = !next.enabled[slot];
        else if (command < KeyClear) {
          StopSearch();
          editing_ = static_cast<int>(slot);
          address_->SetText(std::string(kActions[slot]) + " · 按下新键，按退格键取消");
          address_->SetReadOnly(true);
          address_->RequestFocus();
          return;
        } else next[slot] = 0;
      }
      SaveBindings(next);
      return;
    }
    if (command == ProxyImport || (command >= FirstProxy && command < FirstDownload)) {
      if (!proxy_ || login_ || closing_window_) return;
      if (command == ProxyImport) { import_failed_ = !proxy_->Import(); return; }
      const auto choice = command - FirstProxy;
      if (proxy_->Current(MatchesProxy) == choice) return;
      if (cache_) cache_->Network(false);
      if (!proxy_->Select(static_cast<size_t>(choice), WriteProxy, MatchesProxy)) {
        window_->SetTitle("StarryFish · 代理设置未确认");
        return;
      }
      window_->SetTitle("StarryFish Linux");
      import_failed_ = false;
      UpdateNetwork();
      if (held_home_) {
        held_home_ = false;
        Perform(Home);
      } else {
        ForEachView([&](const auto& tab) {
          if ((!tab.button || tab.id == active_) && GameFrame(tab) && !tab.browser->IsLoading())
            tab.browser->Reload();
        });
      }
      return;
    }
    if (auto item = download_menu_.find(command); item != download_menu_.end()) {
      const auto download = downloads_.find(item->second);
      if (download != downloads_.end()) download->second.callback->Cancel();
      return;
    }
    if (command >= FirstTab) { Select(command - FirstTab); return; }
    auto browser = CurrentBrowser();
    switch (command) {
      case Add: AddTab("about:blank"); break;
      case CloseTab:
        for (auto& tab : tabs_) if (tab.id == active_ && tab.id != 1) {
          if (browser) browser->GetHost()->CloseBrowser(false); else tab.close_pending = true;
          break;
        }
        break;
      case NextTab: case PreviousTab:
        for (size_t i = 0; i < tabs_.size(); ++i) if (tabs_[i].id == active_) {
          Select(tabs_[starryfish::browser::CycleTab(i, tabs_.size(), command == PreviousTab)].id); break;
        }
        break;
      case CacheToggle:
        if (cache_) {
          const bool enabled = !cache_->enabled();
          try {
            AtomicWrite(config_, "cache.state", enabled ? "STARRYFISH-CACHE-ON\n" : "STARRYFISH-CACHE-OFF\n");
            cache_->Enable(enabled);
            UpdateNetwork();
          } catch (...) { std::cerr << "Cache option not saved\n"; }
        }
        break;
      case CacheClear:
        if (cache_) cache_->Clear([](bool success) {
          if (!success) std::cerr << "Static cache clear incomplete\n";
        });
        break;
      case Cooldown:
        skill_ = !skill_;
        if (skill_) strip_.Attach(window_, this, Cooldown);
        else strip_.Detach();
        ForEachView([&](auto& tab) { ConfigureObserver(tab); });
        RenderStrip();
        break;
      case StartBounded: case StartRolling:
        try {
          capture_.Call("gbf_capture_start", command == StartRolling ? R"({"mode":"rolling"})" : "{}");
          ForEachView([&](auto& tab) { ConfigureObserver(tab); });
        } catch (const std::exception&) { std::cerr << "Capture already active or unavailable\n"; }
        break;
      case CaptureStop: capture_.Stop(); break;
      case CaptureClear: capture_.Clear(); break;
      case Dual: ToggleDual(); break;
      case Sync: CopyGame(); break;
      case HideMoba: case HideSecondary: case Bookmarks: case Translation: ToggleFeature(command); break;
      case FindText:
        finding_ = true; address_->SetText(query_); address_->SetPlaceholderText("查找文字 · Enter 下一处 · Esc 退出");
        address_->SetAccessibleName("在页面中查找"); address_->RequestFocus(); address_->SelectAll(false); break;
      case FindNext: case FindPrevious: Search(command == FindNext); break;
      case StopFind: StopSearch(); break;
      case Address: StopSearch(); address_->RequestFocus(); address_->SelectAll(false); break;
      case Menu: menu_->TriggerMenu(); break;
      case Reload: if (browser) browser->Reload(); break;
      case Home:
        if (!tabs_.empty() && tabs_.front().id == 1 && tabs_.front().browser) {
          Select(1);
          tabs_.front().browser->GetMainFrame()->LoadURL(gbrowser::GbfHomeUrl());
        }
        break;
      case HideLoading: ToggleDisplay(); break;
      case Releases: AddTab(starryfish::browser::kReleasesUrl); break;
      case Back: case Forward:
        if (browser) {
          const auto frame = browser->GetMainFrame();
          if (!frame) break;
          const auto source = frame->GetURL().ToString();
          if (gbrowser::CopyableGameRoute<char>(source))
            frame->ExecuteJavaScript(std::string(gbrowser::GameHistorySource(command == Forward)), source, 0);
          else if (command == Forward) browser->GoForward();
          else browser->GoBack();
        }
        break;
      case Minimize: window_->Minimize(); break;
      case Maximize: if (window_->IsMaximized()) window_->Restore(); else window_->Maximize(); break;
      case Close: window_->Close(); break;
      case Theme: dark_ = !dark_; ApplyTheme(); SaveAppearance(); break;
      case Light: case Dark: dark_ = command == Dark; ApplyTheme(); SaveAppearance(); break;
      case LayoutOne: case LayoutTwo: anchor_.Invalidate(); two_rows_ = command == LayoutTwo; Place(); SaveAppearance(); break;
      default: break;
    }
  }
  struct Intent {
    CefRefPtr<CefBrowser> browser;
    shell::DocumentTicket ticket;
    uint64_t attempt;
    std::string source;
  };
  bool Current(const Intent& intent) {
    if (!window_ || closing_window_ || attempt_ != intent.attempt || !intent.browser->IsValid()) return false;
    const auto* tab = Find(intent.browser);
    if (!tab || !tab->epoch.Current(intent.ticket) || (tab->button && active_ != tab->id)) return false;
    auto frame = GameFrame(*tab);
    return frame && frame->GetURL().ToString() == intent.source;
  }
  void CancelProbe() {
    if (probe_) probe_->Cancel();
    probe_ = nullptr;
  }
  void ResumeLogin(const Intent& intent) {
    if (login_ || !Current(intent) || !gbrowser::login::ResumeEntry<char>(intent.source)) return;
    CancelProbe();
    probe_ = cef::LoginChannelProbe::Start(intent.browser,
        [self = CefRefPtr<ShellWindow>(this), intent] { return !self->login_ && self->Current(intent); },
        [self = CefRefPtr<ShellWindow>(this), intent](bool prompt_visible) {
          if (self->attempt_ != intent.attempt) return;
          self->probe_ = nullptr;
          if (!self->login_ && prompt_visible && self->Current(intent)) intent.browser->Reload();
        });
  }
  void FinishClose() {
    if (!window_ || !tabs_.empty() || secondary_ || login_) return;
    CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<ShellWindow> self) {
      if (self->window_ && self->tabs_.empty() && !self->secondary_ && !self->login_) self->window_->Close();
    }, CefRefPtr<ShellWindow>(this)));
  }
  void CancelKeys() {
    if (keys_) keys_->Cancel();
    keys_ = nullptr;
    key_browser_ = 0;
  }
  void StopBinding() {
    if (editing_ < 0) return;
    editing_ = -1;
    if (!address_) return;
    address_->SetReadOnly(false);
    if (auto browser = CurrentBrowser()) {
      auto frame = browser->GetMainFrame();
      if (frame && frame->IsValid()) AddressChanged(browser, frame->GetURL());
    }
  }
  void BindKey(const CefKeyEvent& event) {
    if (editing_ < 0 || (event.modifiers & (EVENTFLAG_IS_REPEAT | EVENTFLAG_CONTROL_DOWN |
        EVENTFLAG_COMMAND_DOWN | EVENTFLAG_SHIFT_DOWN | EVENTFLAG_ALT_DOWN))) return;
    const auto key = keys::NormalizeKey(event.windows_key_code);
    if (!keys::AllowedKey(key) || keys::Modifier(key)) return;
    auto next = bindings_;
    next[editing_] = key;
    StopBinding();
    if (key != 8) SaveBindings(next);
    if (auto browser = CurrentBrowser()) browser->GetHost()->SetFocus(true);
  }
  void SaveBindings(const keys::Bindings& next) {
    if (!keys_writable_) return;
    if (!keys::Valid(next)) { window_->SetTitle("StarryFish · 同一界面的快捷键冲突，未保存"); return; }
    try {
      AtomicWrite(config_, "game-keys.state", keys::Encode(next));
      bindings_ = next;
    } catch (...) { window_->SetTitle("StarryFish · 快捷键未保存"); }
  }
  std::optional<cef::GameKeys::Surface> KeySurface(CefRefPtr<CefBrowser> browser,
                                                const shell::DocumentTicket& ticket) {
    if (!window_ || !window_->IsActive() || window_->IsMinimized() || closing_window_ ||
        !bindings_.master || login_ || editing_ >= 0 || finding_ || !browser->IsValid()) return {};
    auto* tab = Find(browser);
    if (!tab || !tab->epoch.Current(ticket) || !GameFrame(*tab) || !tab->view ||
        !tab->view->IsVisible() || !tab->view->HasFocus() || (tab->button && tab->id != active_)) return {};
    const auto cursor = pointer_.Locate(window_->GetWindowHandle());
    if (!cursor) return {};
    const auto clip = (tab->button ? content_ : left_)->GetBounds();
    const auto size = tab->view->GetSize();
    CefPoint origin(0, 0);
    if (!tab->view->ConvertPointToWindow(origin)) return {};
    const auto scale = window_->GetDisplay()->GetDeviceScaleFactor();
    if (!std::isfinite(scale) || scale < .25 || scale > 8) return {};
    const auto pixel = [scale](int v) { return static_cast<int>(std::lround(v * scale)); };
    return cef::GameKeys::Surface{{pixel(origin.x), pixel(origin.y), pixel(size.width), pixel(size.height),
        pixel(clip.x), pixel(clip.y), pixel(clip.x + clip.width), pixel(clip.y + clip.height)},
        cursor->origin_x, cursor->origin_y, cursor->x, cursor->y};
  }
  bool GameKey(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event) override {
    if (editing_ >= 0 && !address_->HasFocus()) StopBinding();
    if (!bindings_.master || !pointer_.available() || event.type != KEYEVENT_RAWKEYDOWN ||
        event.focus_on_editable_field || event.is_system_key ||
        (event.modifiers & (EVENTFLAG_CONTROL_DOWN | EVENTFLAG_ALT_DOWN | EVENTFLAG_SHIFT_DOWN |
                            EVENTFLAG_COMMAND_DOWN))) return false;
    auto* tab = Find(browser);
    if (!tab || !GameFrame(*tab)) return false;
    const auto mask = keys::Actions(bindings_, event.windows_key_code);
    if (!mask || (!(mask & (1u << 4)) && tab->route.empty())) return false;
    if (event.modifiers & EVENTFLAG_IS_REPEAT) return true;
    if (keys_ && keys_->running() && key_browser_ == browser->GetIdentifier()) {
      keys_->Push(mask);
      return true;
    }
    CancelKeys();
    key_browser_ = browser->GetIdentifier();
    auto self = CefRefPtr<ShellWindow>(this);
    keys_ = new cef::GameKeys(browser, [self, browser, ticket = tab->ticket] {
      return self->KeySurface(browser, ticket);
    }, [self](const auto& target, int x, int y, bool click) {
      if (!self->window_) return false;
      const auto scale = self->window_->GetDisplay()->GetDeviceScaleFactor();
      if (scale <= 0 || self->strip_.Covers(static_cast<int>(x / scale), static_cast<int>(y / scale))) return false;
      return self->pointer_.Dispatch(self->window_->GetWindowHandle(),
          {target.origin_x, target.origin_y, target.cursor_x, target.cursor_y}, x, y, click);
    });
    if (!keys_->Push(mask)) { CancelKeys(); return false; }
    return true;
  }
  void StopSearch() {
    if (!finding_) return;
    finding_ = false;
    if (auto browser = CurrentBrowser()) {
      browser->GetHost()->StopFinding(true);
      AddressChanged(browser, browser->GetMainFrame()->GetURL());
      browser->GetHost()->SetFocus(true);
    }
    address_->SetPlaceholderText("输入网址");
  }
  void Search(bool forward) {
    const auto value = finding_ ? address_->GetText().ToString() : query_;
    if (value.empty()) { Perform(FindText); return; }
    if (auto browser = CurrentBrowser(); browser && value.size() <= 4096) {
      browser->GetHost()->Find(value, forward, false, value == query_);
      query_ = value;
    }
  }
  void LoadFeatures() {
    try {
      if (const auto bytes = ReadPrivateFile(config_, "page-features.state", 64)) {
        const auto settings = PagePreferences::Decode(*bytes);
        if (!settings) throw std::runtime_error("Invalid page settings");
        options_ = *settings;
        restore_dual_ = options_.dual && initial_ == gbrowser::GbfHomeUrl();
      }
    } catch (const std::exception&) {
      features_writable_ = false;
      options_.bookmarks = options_.translation = false;
      std::cerr << "Page settings unavailable; original retained\n";
    }
  }
  bool SaveFeatures(PagePreferences next) {
    if (!features_writable_) return false;
    try {
      AtomicWrite(config_, "page-features.state", next.Encode());
      options_ = next;
      return true;
    } catch (const std::exception&) {
      std::cerr << "Page settings could not be saved\n";
      return false;
    }
  }
  CefRefPtr<CefFrame> GameFrame(const Tab& tab) const {
    if (!tab.browser || tab.tearing_down || tab.close_pending || !tab.epoch.Current(tab.ticket)) return nullptr;
    const auto frame = tab.browser->GetMainFrame();
    if (!frame || !frame->IsValid() || !frame->IsMain() || frame->GetIdentifier() != tab.ticket.main_frame)
      return nullptr;
    const auto url = frame->GetURL().ToString();
    return gbrowser::IsGbfPageUrl(url) && !gbrowser::IsGbfLoginUrl(url) ? frame : nullptr;
  }
  void ApplyRole(const Tab& tab, CefRefPtr<CefFrame> frame) {
    const char* args = tab.button ? "(false,false);" : options_.menu ? "(true,true);" : "(true,false);";
    frame->ExecuteJavaScript(std::string(kGameRoleScript) + args, frame->GetURL(), 0);
  }
  void ApplyPage(const Tab& tab, bool document_end) {
    auto frame = GameFrame(tab);
    if (!frame) return;
    if (hide_loading_) ApplyDisplay(frame);
    ApplyRole(tab, frame);
    const auto url = frame->GetURL();
    if (options_.bookmarks && tab.button) frame->ExecuteJavaScript(kBookmarks, url, 0);
    if (document_end && options_.translation) frame->ExecuteJavaScript(kTranslation, url, 0);
  }
  void ToggleFeature(int action) {
    auto next = options_;
    if (action == HideMoba) next.moba = !next.moba;
    if (action == HideSecondary) next.menu = !next.menu;
    if (action == Bookmarks) next.bookmarks = !next.bookmarks;
    if (action == Translation) next.translation = !next.translation;
    if (!SaveFeatures(next)) return;
    if (action == HideSecondary && secondary_) {
      const int cut = next.menu ? gbrowser::panes::MenuCut(game_width_, measured_menu_) : 0;
      const int delta = crop_ - cut;
      const auto old = Outer();
      auto target = gbrowser::panes::PrimaryAnchoredResize(old, delta, delta, Work(), 640);
      if (target && delta && !window_->IsMaximized() && !window_->IsFullscreen()) {
        anchor_.Invalidate();
        crop_ = cut;
        window_->SetBounds({target->x, target->y, target->width, target->height});
      } else if (!next.menu) {
        crop_ = 0;
      }
    }
    ForEachView([&](auto& tab) {
      const auto frame = GameFrame(tab);
      if (!frame) return;
      if (action == Bookmarks || action == Translation) {
        if ((!login_ || login_opener_ != tab.browser->GetIdentifier()) && !tab.browser->IsLoading())
          tab.browser->Reload();
      } else ApplyRole(tab, frame);
    });
    Place();
  }
  void Measured(int id, cef::GameUi::Geometry geometry) {
    if (!window_ || closing_window_ || !geometry.width) return;
    ForEachView([&](auto& tab) {
      if (tab.id != id || !tab.view) return;
      const auto frame = GameFrame(tab);
      if (!frame || !tab.epoch.AllowsGameMessage(tab.ticket, frame->IsMain(), Origin(frame->GetURL()))) return;
      const double scale = double(tab.view->GetSize().width) / geometry.width;
      if (scale < 0.25 || scale > 4) return;
      // A measurement never changes the outer window. Commit the right crop
      // only when the user next opens the second pane or changes the option.
      if (geometry.menu > 0) measured_menu_ = std::min(512, int(geometry.menu * scale + 0.5));
      const int inset = std::min(256, int(geometry.moba * scale + 0.5));
      if (inset != tab.inset) { tab.inset = inset; if (options_.moba) Place(); }
    });
  }
  void RenderStrip() {
    if (!skill_ || !window_) return;
    const bool left = watch_left_ && secondary_;
    gbrowser::cooldown::Snapshot snapshot;
    ForEachView([&](auto& tab) {
      if ((left ? !tab.button : tab.id == active_) && tab.cooldown) snapshot = tab.cooldown->snapshot();
    });
    strip_.Render(snapshot, left, dark_);
  }
  void ConfigureObserver(Tab& tab) {
    if (closing_window_ || !GameFrame(tab) || (!skill_ && capture_.Active().empty())) {
      if (tab.cooldown) { tab.cooldown->Detach(); tab.cooldown = nullptr; }
      return;
    }
    if (tab.cooldown) {
      tab.cooldown->Listen(skill_);
      tab.cooldown->Tick();
      return;
    }
    auto current = [self = CefRefPtr<ShellWindow>(this), browser = tab.browser, ticket = tab.ticket]() -> Tab* {
      if (!self->window_ || self->closing_window_ || !browser->IsValid()) return nullptr;
      auto* view = self->Find(browser);
      return view && view->epoch.Current(ticket) && self->GameFrame(*view) ? view : nullptr;
    };
    tab.cooldown = new cef::CooldownObserver(tab.browser, [current](const std::string& document) {
      const auto* view = current();
      if (!view || view->route.empty() || !gbrowser::IsGbfPageUrl(document) || gbrowser::IsGbfLoginUrl(document))
        return false;
      const auto route = gbrowser::cooldown::BattleRoute(document);
      return route.empty() || route == view->route;
    }, gbrowser::cooldown::BattleResponse,
        [self = CefRefPtr<ShellWindow>(this)](const auto&) { self->RenderStrip(); },
        &capture_, static_cast<size_t>(tab.id), [current](const std::string& source) {
          return current() && gbrowser::IsGbfPageUrl(source) && !gbrowser::IsGbfLoginUrl(source);
        }, skill_);
  }
  void ReadPointer() {
    const auto pointer = window_->IsActive() && !window_->IsMinimized() && !closing_window_ ?
        pointer_.Read(window_->GetWindowHandle(), window_->GetDisplay()->GetDeviceScaleFactor()) : std::nullopt;
    if (!pointer) { prior_.reset(); middle_tab_ = 0; strip_.CancelDrag(); return; }
    const bool pressed = prior_ && pointer->left && !prior_->left;
    const auto hit = [&](const CefRect& rect) {
      return pointer->x >= rect.x && pointer->x < rect.x + rect.width &&
             pointer->y >= rect.y && pointer->y < rect.y + rect.height;
    };
    const bool overlay = skill_ && strip_.PointerEvent(*pointer, pressed);
    if (pressed && !overlay && (hit(content_->GetBounds()) || (dual_ && hit(left_->GetBounds())))) {
      watch_left_ = dual_ && hit(left_->GetBounds());
      RenderStrip();
    }
    if (prior_ && pointer->middle != prior_->middle) {
      // Match hit testing to rightmost-first painting, including compressed tabs.
      int id = 0;
      for (auto it = tabs_.rbegin(); it != tabs_.rend(); ++it)
        if (hit(it->button->GetBounds())) { id = it->id; break; }
      if (pointer->middle) middle_tab_ = id;
      else {
        if (id > 1 && middle_tab_ == id) {
          for (auto& tab : tabs_) if (tab.id == id && !tab.tearing_down) {
            if (tab.browser) tab.browser->GetHost()->CloseBrowser(false);
            else tab.close_pending = true;
            break;
          }
        }
        middle_tab_ = 0;
      }
    }
    prior_ = pointer;
  }
  void SchedulePointer() {
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<ShellWindow> self) {
      if (!self->window_) return;
      self->ReadPointer();
      self->SchedulePointer();
    }, CefRefPtr<ShellWindow>(this)), window_->IsActive() ? 24 : 250);
  }
  void ScheduleMeasurements() {
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<ShellWindow> self) {
      if (!self->window_) return;
      if (!self->closing_window_) self->ForEachView([&](auto& tab) { self->ConfigureObserver(tab); });
      if (!self->closing_window_ && !self->window_->IsMinimized()) {
        self->ForEachView([&](auto& tab) {
          if (tab.ui && (tab.id == self->active_ || !tab.button) && self->GameFrame(tab))
            tab.ui->Poll();
        });
      }
      self->ScheduleMeasurements();
    }, CefRefPtr<ShellWindow>(this)), 750);
  }

  using Area = gbrowser::panes::Rect;
  Area Outer() const {
    auto r = window_->GetBoundsInScreen();
    return {r.x, r.y, r.width, r.height};
  }
  Area Work() const {
    auto r = window_->GetDisplay()->GetWorkArea();
    return {r.x, r.y, r.width, r.height};
  }
  void PlaceGames(shell::Rect region) {
    Area primary{region.x, region.y, region.width, region.height};
    const auto position = [&](Tab& tab, Area bounds, int extra) {
      if (!tab.view) return;
      const int inset = options_.moba && GameFrame(tab) ? tab.inset : 0;
      tab.view->SetBounds({-inset, 0, bounds.width + inset + extra, bounds.height});
    };
    if (dual_) {
      const auto split = gbrowser::panes::SplitGame(primary, game_width_, crop_);
      primary = split.primary;
      const auto l = split.secondary;
      left_->SetBounds({l.x, l.y, l.width, l.height});
      if (secondary_) position(*secondary_, l, split.clipped);
    }
    left_->SetVisible(dual_);
    content_->SetBounds({primary.x, primary.y, primary.width, primary.height});
    for (auto& tab : tabs_) position(tab, primary, 0);
  }
  bool Resize(const gbrowser::panes::ResizePlan& plan) {
    if (!transition_.Begin(plan)) return false;
    const bool committed = transition_.Commit(transition_.generation(), [&](const auto& change) {
      dual_ = change.opening;
      const auto& r = change.to;
      window_->SetBounds({r.x, r.y, r.width, r.height});
      return window_ && !closing_window_;
    });
    if (committed) Place();
    return committed;
  }
  void ToggleDual() {
    restore_dual_ = false;
    if (transition_.active() || closing_window_ || window_->IsMaximized() || window_->IsMinimized() ||
        window_->IsFullscreen()) return;
    if (!secondary_) { OpenDual(); return; }
    if (secondary_->close_pending || secondary_->tearing_down) return;
    secondary_->close_pending = true;
    if (secondary_->browser) secondary_->browser->GetHost()->CloseBrowser(false);
  }
  void OpenDual() {
    if (tabs_.empty() || tabs_.front().id != 1 || !tabs_.front().browser || secondary_ ||
        window_->IsMaximized() || window_->IsFullscreen() || next_id_ == std::numeric_limits<int>::max()) return;
    const auto frame = GameFrame(tabs_.front());
    if (login_ || !frame || !tabs_.front().loaded || tabs_.front().browser->IsLoading()) return;
    const auto url = frame->GetURL().ToString();
    if (!gbrowser::CopyableGameRoute<char>(url)) return;
    Select(1);
    game_width_ = content_->GetSize().width;
    crop_ = options_.menu ? gbrowser::panes::MenuCut(game_width_, measured_menu_) : 0;
    const auto work = Work();
    const auto plan = anchor_.Open(Outer(), work, game_width_, crop_);
    if (!plan) {
      window_->SetTitle("StarryFish · 工作区宽度不足，请先缩小窗口再打开双窗");
      return;
    }
    if (!Resize(*plan) || !transition_.CanCreate(dual_)) return;
    anchor_.Save(*plan, work);
    outer_after_ = plan->to;
    const int id = next_id_++;
    auto view = CefBrowserView::CreateBrowserView(client_, url, CefBrowserSettings(), nullptr, nullptr, new ViewDelegate());
    if (!view) { Collapse(); return; }
    secondary_.emplace(Tab{id, view, nullptr, shell::DocumentEpoch(1, static_cast<uint64_t>(id)), {}, "副窗"});
    left_->AddChildView(view);
    Place();
    auto next = options_;
    next.dual = true;
    SaveFeatures(next);
  }
  void Collapse() {
    if (!window_ || closing_window_ || !dual_) return;
    const auto plan = anchor_.Close(Outer(), Work(), left_->GetSize().width);
    if (!Resize(plan)) return;
    anchor_.Invalidate();
    auto next = options_;
    next.dual = false;
    SaveFeatures(next);
  }
  void CopyGame() {
    const auto source = CurrentBrowser();
    if (login_ || !source || source->IsLoading() || !secondary_ || !secondary_->browser || secondary_->close_pending || secondary_->tearing_down) return;
    const auto* primary = Find(source);
    if (!primary || !primary->loaded || !secondary_->loaded || secondary_->browser->IsLoading()) return;
    const auto left = GameFrame(*secondary_);
    const auto right = GameFrame(*primary);
    if (!left || !right || !left->IsValid() || !right->IsValid()) return;
    const auto url = right->GetURL().ToString();
    const auto action = gbrowser::PlanGameCopy<char>(url, left->GetURL().ToString());
    if (action == gbrowser::GameCopy::Reload) secondary_->browser->Reload();
    if (action == gbrowser::GameCopy::Navigate) left->LoadURL(url);
  }
  void LoadDisplay() {
    try {
      const auto bytes = ReadPrivateFile(config_, "loading-display.state", 64);
      if (!bytes) return;
      const auto hidden = starryfish::browser::DecodeHiddenLoading(*bytes);
      if (!hidden) throw std::runtime_error("Invalid display setting");
      hide_loading_ = *hidden;
    } catch (const std::exception&) {
      display_writable_ = false;
      std::cerr << "Loading display setting unavailable; original retained\n";
    }
  }
  void ApplyDisplay(CefRefPtr<CefFrame> frame) {
    if (!frame || !frame->IsMain() || !frame->IsValid()) return;
    const auto url = frame->GetURL().ToString();
    if (!url.starts_with("https://game.granbluefantasy.jp/") || !gbrowser::IsGbfPageUrl(url)) return;
    // The fixed script also checks the actual top-level origin when it runs.
    frame->ExecuteJavaScript(starryfish::browser::LoadingDisplayScript(hide_loading_), url, 0);
  }
  void ToggleDisplay() {
    if (!display_writable_) return;
    try {
      AtomicWrite(config_, "loading-display.state", starryfish::browser::EncodeHiddenLoading(!hide_loading_));
    } catch (const std::exception&) {
      std::cerr << "Loading display setting could not be saved\n";
      return;
    }
    hide_loading_ = !hide_loading_;
    ForEachView([&](auto& tab) {
      if (tab.browser && !tab.tearing_down && !tab.close_pending) ApplyDisplay(tab.browser->GetMainFrame());
    });
  }
  void LoadAppearance() {
    try {
      const auto contents = ReadPrivateFile(config_, "shell-settings.json", 4096);
      if (!contents) return;
      const auto value = CefParseJSON(*contents, JSON_PARSER_RFC);
      if (!value || value->GetType() != VTYPE_DICTIONARY) throw std::runtime_error("Invalid appearance");
      const auto object = value->GetDictionary();
      if (object->GetSize() != 3 || object->GetType("schema") != VTYPE_INT || object->GetInt("schema") != 1 ||
          object->GetType("dark") != VTYPE_BOOL || object->GetType("layout") != VTYPE_INT ||
          (object->GetInt("layout") != 1 && object->GetInt("layout") != 2))
        throw std::runtime_error("Unsupported appearance");
      dark_ = object->GetBool("dark"); two_rows_ = object->GetInt("layout") == 2;
    } catch (const std::exception&) {
      settings_writable_ = false;
      std::cerr << "Shell appearance is invalid or unsafe; original retained, using defaults\n";
    }
  }
  void SaveAppearance() {
    if (!settings_writable_) return;
    auto object = CefDictionaryValue::Create();
    object->SetInt("schema", 1); object->SetBool("dark", dark_); object->SetInt("layout", two_rows_ ? 2 : 1);
    auto value = CefValue::Create(); value->SetDictionary(object);
    try { AtomicWrite(config_, "shell-settings.json", CefWriteJSON(value, JSON_WRITER_DEFAULT)); }
    catch (const std::exception&) { std::cerr << "Shell appearance could not be saved\n"; }
  }
  void ApplyTheme(bool notify = true) {
    if (!window_ || !address_ || !menu_) return;
    const auto colors = shell::BluePalette(dark_);
    window_->SetBackgroundColor(colors.background); content_->SetBackgroundColor(colors.background);
    address_->SetBackgroundColor(colors.surface);
    window_->SetThemeColor(CEF_ColorTextfieldBackground, colors.surface);
    window_->SetThemeColor(CEF_ColorTextfieldForeground, colors.ink);
    window_->SetThemeColor(CEF_ColorTextfieldSelectionBackground, colors.selected);
    window_->SetThemeColor(CEF_ColorTextfieldSelectionForeground, colors.ink);
    for (auto& button : buttons_) {
      button->SetBackgroundColor(colors.background); button->SetEnabledTextColors(colors.ink);
      button->SetTextColor(CEF_BUTTON_STATE_DISABLED, colors.muted);
    }
    menu_->SetBackgroundColor(colors.background); menu_->SetEnabledTextColors(colors.ink);
    for (auto& tab : tabs_) {
      tab.button->SetBackgroundColor(tab.id == active_ ? colors.selected : colors.surface);
      tab.button->SetEnabledTextColors(colors.ink);
    }
    RenderStrip();
    if (notify) window_->ThemeChanged();
  }
  void Place() {
    if (!window_ || !address_ || !menu_ || placing_ || transition_.active()) return;
    placing_ = true;
    const auto size = window_->GetSize();
    const auto layout = shell::Layout(size.width, size.height, two_rows_, tabs_.size());
    for (auto& button : buttons_) {
      shell::Rect bounds;
      switch (button->GetID()) {
        case Reload: bounds = layout.reload; break; case Add: bounds = layout.add; break;
        case Minimize: bounds = layout.minimize; break; case Maximize: bounds = layout.maximize; break;
        case Close: bounds = layout.close; break; case Theme: bounds = layout.theme; break;
        case Title: bounds = layout.title; break; default: break;
      }
      button->SetBounds(Bounds(bounds));
    }
    address_->SetBounds(Bounds(layout.address)); menu_->SetBounds(Bounds(layout.menu));
    PlaceGames(layout.content);
    strip_.Layout(layout.content);
    const gbrowser::icon_tabs::Layout icons(layout.tabs.width, layout.tabs.height, tabs_.size());
    for (size_t i = 0; i < tabs_.size(); ++i) {
      auto bounds = icons.Item(i); bounds.x += layout.tabs.x; bounds.y += layout.tabs.y;
      tabs_[i].button->SetBounds(Bounds(bounds));
    }
    CefDraggableRegion drag; drag.bounds = Bounds(layout.title); drag.draggable = true;
    window_->SetDraggableRegions({drag});
    placing_ = false;
  }

  CefRefPtr<CefClient> client_;
  std::string initial_;
  std::filesystem::path config_;
  std::shared_ptr<CacheRouter> router_;
  std::shared_ptr<cache::Service> cache_;
  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefPanel> content_, left_;
  CefRefPtr<CefTextfield> address_;
  CefRefPtr<CefMenuButton> menu_;
  std::vector<CefRefPtr<CefLabelButton>> buttons_;
  std::vector<Tab> tabs_;
  int next_id_ = 1, active_ = 0;
  bool dark_ = false, two_rows_ = false, placing_ = false, closing_window_ = false;
  gbrowser::panes::Anchor anchor_;
  gbrowser::panes::DualTransition<gbrowser::panes::ResizePlan> transition_;
  Area outer_after_{};
  std::optional<Tab> secondary_;
  PagePreferences options_;
  std::optional<ProxyOptions> proxy_;
  bool held_home_ = false, import_failed_ = false;
  int game_width_ = 0, crop_ = 0, measured_menu_ = 0;
  bool dual_ = false, restore_dual_ = false, features_writable_ = true;
  CefRefPtr<cef::LoginClient> login_;
  CefRefPtr<cef::LoginChannelProbe> probe_;
  int login_opener_ = -1, login_popup_ = -1;
  uint64_t attempt_ = 0;
  struct ActiveDownload { int percent; CefRefPtr<CefDownloadItemCallback> callback; };
  std::map<uint32_t, ActiveDownload> downloads_;
  std::map<int, uint32_t> download_menu_;
  size_t completed_ = 0;
  capture::CaptureSession capture_;
  std::unique_ptr<posix::CaptureServer> server_;
  CooldownStrip strip_;
  bool skill_ = false, watch_left_ = false;
  WindowPointer pointer_;
  keys::Bindings bindings_ = keys::Defaults();
  CefRefPtr<cef::GameKeys> keys_;
  int key_browser_ = 0, editing_ = -1;
  bool keys_writable_ = true;
  std::optional<Pointer> prior_;
  int middle_tab_ = 0;
  bool finding_ = false;
  std::string query_;
  bool settings_writable_ = true;
  bool display_writable_ = true, hide_loading_ = false;
  IMPLEMENT_REFCOUNTING(ShellWindow);
};
}  // namespace

CefRefPtr<DesktopShell> CreateDesktopShell(CefRefPtr<CefClient> client,
                                         const std::string& initial_url,
                                         const std::filesystem::path& config,
                                         const std::filesystem::path& cache,
                                         std::shared_ptr<CacheRouter> router) {
  CefRefPtr<ShellWindow> shell = new ShellWindow(client, initial_url, config, cache, std::move(router));
  CefWindow::CreateTopLevelWindow(shell);
  return shell;
}
}  // namespace starryfish::linux_host
