#include "include/cef_app.h"
#include "include/base/cef_compiler_specific.h"
#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_command_line.h"
#include "include/cef_display_handler.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_load_handler.h"
#include "include/cef_keyboard_handler.h"
#include "include/cef_focus_handler.h"
#include "include/cef_request_handler.h"
#include "include/cef_jsdialog_handler.h"
#include "include/cef_request_context.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_helpers.h"
#include "platform_paths.h"
#include "diagnostics.h"
#include "desktop_shell.h"
#include "cache_router.h"
#include "gbf_policy.h"
#include "capture_host.h"
#include "download_prompt.h"
#include <charconv>
#include <string_view>
#include "browser_policy.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <vector>

namespace {

class BrowserClient final : public CefClient,
                            public CefDisplayHandler,
                            public CefLoadHandler,
                            public CefKeyboardHandler,
                            public CefFocusHandler,
                            public CefDownloadHandler,
                            public CefRequestHandler,
                            public CefJSDialogHandler,
                            public CefLifeSpanHandler {
 public:
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefFocusHandler> GetFocusHandler() override { return this; }
  void OnGotFocus(CefRefPtr<CefBrowser> browser) override {
    if (shell_) shell_->BrowserFocused(browser);
  }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override { return this; }
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
  bool CanDownload(CefRefPtr<CefBrowser>, const CefString& url, const CefString& method) override {
    return method == "GET" && gbrowser::IsBrowserNetworkUrl(url) && !gbrowser::IsGbfLoginUrl(url);
  }
  bool OnBeforeDownload(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item,
                        const CefString&, CefRefPtr<CefBeforeDownloadCallback> callback) override {
    const auto allowed = [](const CefString& url) {
      return gbrowser::IsBrowserNetworkUrl(url) && !gbrowser::IsGbfLoginUrl(url);
    };
    if (shell_ && item->IsValid() && allowed(item->GetURL()) && allowed(item->GetOriginalUrl()) &&
        browser->GetMainFrame() && allowed(browser->GetMainFrame()->GetURL()) &&
        starryfish::cef::PrepareDownloadPrompt(browser->GetHost()->GetRequestContext()))
      callback->Continue(CefString(), true);
    return true;  // No fallback to an unprompted default path.
  }
  void OnDownloadUpdated(CefRefPtr<CefBrowser>, CefRefPtr<CefDownloadItem> item,
                         CefRefPtr<CefDownloadItemCallback> callback) override {
    if (shell_ && item->IsValid()) shell_->Download(item, callback);
  }
  const auto& cache_router() const { return router_; }
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(
      CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame>, CefRefPtr<CefRequest>,
      bool navigation, bool download, const CefString&, bool&) override {
    if (!browser || navigation || download) return nullptr;
    return router_->Handler(browser->GetIdentifier());
  }
  void SetShell(CefRefPtr<starryfish::linux_host::DesktopShell> shell) {
    shell_ = shell;
    for (const auto& browser : browsers_) shell_->BrowserCreated(browser);
  }
  void OnDialogClosed(CefRefPtr<CefBrowser>) override { if (shell_) shell_->DialogClosed(); }
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefRequest> request, bool, bool) override {
    return frame->IsMain() && shell_ && !shell_->AllowNavigation(browser, request->GetURL());
  }
  void OnLoadStart(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                   CefLoadHandler::TransitionType) override {
    if (frame->IsMain() && shell_) shell_->NavigationStarted(browser);
  }
  void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int status) override {
    if (frame && frame->IsMain() && shell_) shell_->MainResponse(browser, frame, status);
  }
  void OnAddressChange(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                       const CefString& url) override {
    if (frame->IsMain() && shell_) shell_->AddressChanged(browser, url);
  }
  void OnFaviconURLChange(CefRefPtr<CefBrowser> browser, const std::vector<CefString>& urls) override {
    if (shell_) shell_->FaviconChanged(browser, urls);
  }
  bool OnBeforePopup(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int popup,
                     const CefString& target, const CefString& name, CefLifeSpanHandler::WindowOpenDisposition,
                     bool gesture, const CefPopupFeatures&, CefWindowInfo&, CefRefPtr<CefClient>& client,
                     CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool* no_access) override {
    if (!shell_ || shell_->Popup(browser, frame, popup, target, name, gesture, client)) return true;
    *no_access = false;
    return false;
  }
  void OnBeforePopupAborted(CefRefPtr<CefBrowser> browser, int popup) override {
    if (shell_) shell_->PopupAborted(browser->GetIdentifier(), popup);
  }

  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event,
                     CefEventHandle, bool*) override {
    if (shell_ && shell_->GameKey(browser, event)) return true;
    if (event.type != KEYEVENT_RAWKEYDOWN || !(event.modifiers & EVENTFLAG_CONTROL_DOWN) ||
        (event.modifiers & (EVENTFLAG_ALT_DOWN | EVENTFLAG_COMMAND_DOWN))) return false;
    using starryfish::browser::Shortcut;
    const auto action = starryfish::browser::MatchShortcut(event.windows_key_code, true,
        (event.modifiers & EVENTFLAG_SHIFT_DOWN) != 0, false);
    const bool more = action == Shortcut::ZoomIn;
    const bool less = action == Shortcut::ZoomOut;
    if (!more && !less && action != Shortcut::ZoomReset) return false;
    constexpr std::array<double, 12> scales{0.5, 0.67, 0.8, 0.9, 1.0, 1.1,
                                          1.25, 1.5, 1.75, 2.0, 2.5, 3.0};
    const double current = std::pow(1.2, browser->GetHost()->GetZoomLevel());
    double target = 1.0;
    if (more) {
      const auto next = std::upper_bound(scales.begin(), scales.end(), current + 0.001);
      target = next == scales.end() ? scales.back() : *next;
    } else if (less) {
      const auto next = std::lower_bound(scales.begin(), scales.end(), current - 0.001);
      target = next == scales.begin() ? scales.front() : *std::prev(next);
    }
    browser->GetHost()->SetZoomLevel(std::log(target) / std::log(1.2));
    if (CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("diagnostic-page") == "input") {
      const auto view = CefBrowserView::GetForBrowser(browser);
      if (view && view->GetWindow())
        view->GetWindow()->SetTitle("StarryFish 输入与缩放检查 — " +
                                    std::to_string(static_cast<int>(std::lround(target * 100))) + "%");
    }
    return true;
  }

  void OnLoadingStateChange(CefRefPtr<CefBrowser> browser, bool loading,
                            bool, bool) override {
    if (!loading && shell_) shell_->NavigationFinished(browser);
    if (!loading && CefCommandLine::GetGlobalCommandLine()->HasSwitch("diagnostic-page"))
      starryfish::linux_host::ReportDiagnosticPage(browser);
  }

  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    CEF_REQUIRE_UI_THREAD();
    browsers_.push_back(browser);
    if (shell_) shell_->BrowserCreated(browser);
  }

  void OnTitleChange(CefRefPtr<CefBrowser> browser,
                     const CefString& title) override {
    CEF_REQUIRE_UI_THREAD();
    if (shell_) { shell_->TitleChanged(browser, title); return; }
    const auto browser_view = CefBrowserView::GetForBrowser(browser);
    if (browser_view) {
      const auto window = browser_view->GetWindow();
      if (window) {
        window->SetTitle("StarryFish Linux — " + title.ToString());
      }
    }
  }

  bool DoClose(CefRefPtr<CefBrowser> browser) override {
    CEF_REQUIRE_UI_THREAD();
    return shell_ && shell_->BrowserReadyToClose(browser);
  }

  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
    CEF_REQUIRE_UI_THREAD();
    browsers_.erase(
        std::remove_if(browsers_.begin(), browsers_.end(),
                       [browser](const CefRefPtr<CefBrowser>& candidate) {
                         return candidate->IsSame(browser);
                       }),
        browsers_.end());
    if (shell_) shell_->BrowserClosed(browser);
    else if (browsers_.empty()) CefQuitMessageLoop();
  }

 private:
  CefRefPtr<starryfish::linux_host::DesktopShell> shell_;
  const std::shared_ptr<starryfish::linux_host::CacheRouter> router_ =
      std::make_shared<starryfish::linux_host::CacheRouter>();
  std::vector<CefRefPtr<CefBrowser>> browsers_;
  IMPLEMENT_REFCOUNTING(BrowserClient);
};

class StarryFishApp final : public CefApp,
                            public CefBrowserProcessHandler {
 public:
  StarryFishApp() : client_(new BrowserClient) {}
  void SetPaths(const starryfish::linux_host::Paths& paths) { paths_ = paths; }

  void OnBeforeCommandLineProcessing(const CefString& process_type,
                                     CefRefPtr<CefCommandLine> command_line) override {
    if (process_type.empty()) {
      command_line->AppendSwitchWithValue("ozone-platform", "x11");
      // Chrome bootstrap otherwise discovers system-installed extensions and
      // can start their native messaging hosts, even in a fresh XDG profile.
      // Linux helpers will use explicitly reviewed host adapters instead.
      command_line->AppendSwitch("disable-extensions");
    }
  }

  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override {
    return this;
  }

  CefRefPtr<CefClient> GetDefaultClient() override { return client_; }

  void OnContextInitialized() override {
    CEF_REQUIRE_UI_THREAD();
    const auto command = CefCommandLine::GetGlobalCommandLine();
    const auto initial_url = command->HasSwitch("diagnostic-page")
        ? starryfish::linux_host::DiagnosticUrl(command->GetSwitchValue("diagnostic-page"))
        : (command->HasSwitch("smoke-test") ? "about:blank" : gbrowser::GbfHomeUrl());
    client_->SetShell(starryfish::linux_host::CreateDesktopShell(
        client_, initial_url, paths_.config, paths_.cache, client_->cache_router()));
  }

 private:
  CefRefPtr<BrowserClient> client_;
  starryfish::linux_host::Paths paths_;
  IMPLEMENT_REFCOUNTING(StarryFishApp);
};

}  // namespace

NO_STACK_PROTECTOR int main(int argc, char* argv[]) {
  if (argc == 4 && std::string_view(argv[1]) == "--capture-mcp" &&
      std::string_view(argv[2]) == "--browser-pid") {
    pid_t pid = 0;
    const std::string_view text(argv[3]);
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, pid);
    if (parsed.ec != std::errc{} || parsed.ptr != end || pid <= 0) return 2;
    return starryfish::capture::RunCaptureMcp(pid);
  }
  CefMainArgs main_args(argc, argv);
  CefRefPtr<StarryFishApp> app(new StarryFishApp);
  // Child processes must not prepare directories or compete for the profile lock.
  const int subprocess_result = CefExecuteProcess(main_args, app, nullptr);
  if (subprocess_result >= 0) {
    return subprocess_result;
  }

  try {
    const auto command = CefCommandLine::CreateCommandLine();
    command->InitFromArgv(argc, argv);
    CefCommandLine::SwitchMap switches;
    command->GetSwitches(switches);
    CefCommandLine::ArgumentList arguments;
    command->GetArguments(arguments);
    if (!arguments.empty() || (command->HasSwitch("smoke-test") &&
                              command->HasSwitch("diagnostic-page"))) return 2;
    for (const auto& option : switches) {
      const bool smoke = option.first == "smoke-test" && option.second.empty();
      const bool diagnostic = option.first == "diagnostic-page" &&
          (option.second == "input" || option.second == "gpu" || option.second == "sandbox");
      if (!smoke && !diagnostic) {
        std::cerr << "Supported: --smoke-test or --diagnostic-page=input|gpu|sandbox\n";
        return 2;
      }
    }
    const auto paths = starryfish::linux_host::ResolvePaths([](const char* key) {
      const auto* value = std::getenv(key);
      return value ? std::string(value) : std::string();
    });
    starryfish::linux_host::PreparePaths(paths);
    app->SetPaths(paths);
    const starryfish::linux_host::ProfileLock profile_lock(paths.data);
    CefSettings settings;
    // Alloy style uses modern Chrome bootstrap and owns the browser chrome.
    settings.no_sandbox = false;
    // Chromium persistent profile data belongs in DATA_HOME, not disposable CACHE_HOME.
    CefString(&settings.root_cache_path) = (paths.data / "UserData").string();
    CefString(&settings.cache_path) = (paths.data / "UserData/Default").string();
    settings.log_severity = LOGSEVERITY_DISABLE;
    if (!CefInitialize(main_args, settings, app, nullptr)) {
      return CefGetExitCode();
    }

    CefRunMessageLoop();
    CefShutdown();
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "StarryFish Linux startup stopped: " << error.what() << '\n';
    return 3;
  }
}
