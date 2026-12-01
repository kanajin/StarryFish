#include "storage_guard_probe.h"
#include "include/base/cef_callback.h"
#include "include/cef_client.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_browser_view_delegate.h"
#include "include/views/cef_window.h"
#include "include/views/cef_window_delegate.h"
#include "include/wrapper/cef_closure_task.h"
#include <atomic>
#include <iostream>

namespace {
int result = 1;
CefRefPtr<CefBrowser> active;
class Guard : public CefRequestContextHandler, public CefResourceRequestHandler {
 public:
  explicit Guard(std::string page) : page_(std::move(page)) {}
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
      CefRefPtr<CefRequest> request, bool, bool, const CefString&, bool& disable) override {
    ++seen;
    if (request->GetURL() == page_) return nullptr;
    disable = true; ++blocked; return this;
  }
  std::atomic<int> seen{0}, blocked{0};
 private:
  const std::string page_;
  IMPLEMENT_REFCOUNTING(Guard);
};
class Client : public CefClient, public CefLifeSpanHandler, public CefLoadHandler, public CefDevToolsMessageObserver {
 public:
  Client(std::string id, CefRefPtr<Guard> guard) : id_(std::move(id)), guard_(guard) {}
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    active = browser; registration_ = browser->GetHost()->AddDevToolsMessageObserver(this);
    CefPostDelayedTask(TID_UI, base::BindOnce([] { CloseStorageGuardProbe(); }), 12000);
  }
  void OnBeforeClose(CefRefPtr<CefBrowser>) override {
    registration_ = nullptr; active = nullptr; CefQuitMessageLoop();
  }
  void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int status) override {
    if (!frame->IsMain() || started_ || status != 200 || frame->GetURL() != "chrome-extension://" + id_ + "/control.html") return;
    started_ = true;
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<Client> self, CefRefPtr<CefBrowser> browser) {
      if (!browser->IsValid()) return;
      auto args = CefDictionaryValue::Create(); args->SetString("id", self->id_); args->SetString("storageArea", "local");
      auto keys = CefListValue::Create(); keys->SetString(0, "workerStarts"); keys->SetString(1, "pageStarts"); args->SetList("keys", keys);
      browser->GetHost()->ExecuteDevToolsMethod(1, "Extensions.getStorageItems", args);
    }, CefRefPtr<Client>(this), browser), 2500);
  }
  void OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, ErrorCode code,
      const CefString&, const CefString&) override {
    if (!frame->IsMain() || started_ || code != ERR_BLOCKED_BY_CLIENT || ++attempts_ > 20) return;
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> browser, std::string url) {
      if (browser->IsValid()) browser->GetMainFrame()->LoadURL(url);
    }, browser, "chrome-extension://" + id_ + "/control.html"), 100);
  }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int message, bool success, const void* data, size_t size) override {
    if (message != 1 || size > 4096) return;
    auto parsed = CefParseJSON(CefString(static_cast<const char*>(data), size), JSON_PARSER_RFC);
    auto reply = parsed && parsed->GetType() == VTYPE_DICTIONARY ? parsed->GetDictionary() : nullptr;
    auto values = reply ? reply->GetDictionary("data") : nullptr;
    bool valid = success && values;
    for (const std::string key : {"workerStarts", "pageStarts"}) {
      valid = valid && (!values->HasKey(key) || (values->GetType(key) == VTYPE_INT && values->GetInt(key) >= 0 && values->GetInt(key) <= 10));
    }
    if (valid) {
      std::cout << "GUARD read=1\nGUARD worker_starts=" << values->GetInt("workerStarts")
                << "\nGUARD page_starts=" << values->GetInt("pageStarts")
                << "\nGUARD context_seen=" << (guard_ ? guard_->seen.load() : 0)
                << "\nGUARD context_blocked=" << (guard_ ? guard_->blocked.load() : 0) << std::endl;
      result = 0;
    }
    CefPostTask(TID_UI, base::BindOnce([] { CloseStorageGuardProbe(); }));
  }
 private:
  const std::string id_;
  CefRefPtr<Guard> guard_;
  CefRefPtr<CefRegistration> registration_;
  bool started_ = false;
  int attempts_ = 0;
  IMPLEMENT_REFCOUNTING(Client);
};
class View : public CefBrowserViewDelegate {
 public:
  cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; }
 private:
  IMPLEMENT_REFCOUNTING(View);
};
class Window : public CefWindowDelegate {
 public:
  explicit Window(CefRefPtr<CefBrowserView> view) : view_(view) {}
  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    window->AddChildView(view_); window->SetSize(CefSize(640, 480));
    window->SetTitle("StarryFish synthetic storage isolation experiment"); window->Show();
  }
  bool CanClose(CefRefPtr<CefWindow>) override { auto browser = view_->GetBrowser(); return !browser || browser->GetHost()->TryCloseBrowser(); }
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; }
 private:
  CefRefPtr<CefBrowserView> view_;
  IMPLEMENT_REFCOUNTING(Window);
};
class App : public CefApp, public CefBrowserProcessHandler {
 public:
  App(std::string extension, std::string id, bool guarded) : extension_(std::move(extension)), id_(std::move(id)), guarded_(guarded) {}
  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }
  void OnBeforeCommandLineProcessing(const CefString& process, CefRefPtr<CefCommandLine> command) override {
    if (!process.empty()) return;
    command->AppendSwitch("use-mock-keychain"); command->AppendSwitchWithValue("load-extension", extension_);
    command->AppendSwitch("disable-background-networking"); command->AppendSwitch("no-first-run");
    command->AppendSwitch("no-default-browser-check"); command->AppendSwitch("disable-component-update");
    command->AppendSwitchWithValue("host-resolver-rules", "MAP * ~NOTFOUND, EXCLUDE 127.0.0.1");
  }
  void OnContextInitialized() override {
    const auto page = "chrome-extension://" + id_ + "/control.html";
    CefRefPtr<Guard> guard = guarded_ ? new Guard(page) : nullptr;
    auto context = guarded_ ? CefRequestContext::CreateContext(CefRequestContext::GetGlobalContext(), guard) : CefRequestContext::GetGlobalContext();
    CefBrowserSettings settings; if (guarded_) settings.javascript = STATE_DISABLED;
    auto view = CefBrowserView::CreateBrowserView(new Client(id_, guard), page, settings, nullptr, context, new View);
    CefWindow::CreateTopLevelWindow(new Window(view));
  }
 private:
  const std::string extension_, id_;
  const bool guarded_;
  IMPLEMENT_REFCOUNTING(App);
};
}
void PrepareStorageGuardFixture(const starryfish::mac::PrivateDirectory& root, const std::string& port, bool resume) {
  if (!resume) root.CreateChild("GuardExtension");
  starryfish::mac::PrivateDirectory extension(root.path() / "GuardExtension");
  const std::string endpoint = "http://127.0.0.1:" + port;
  const auto script = [&endpoint](const std::string& key, const std::string& path) {
    if (key == "workerStarts") return std::string(R"js(chrome.storage.local.get().then(s=>{
const old=Object.hasOwn(s,'workerStarts');
const types=[true,false,0,1,-3.25,1.25e-7,2147483648,9007199254740991,Number.MIN_VALUE,Number.MAX_VALUE,null,'string'];
if(old && !(s.workerStarts>0 && s.payload?.unicode==='中文🍀' && s.payload.nul==='a\0b' && JSON.stringify(s.payload.nested)===JSON.stringify([true,null,1.5,[]]) && s.bulk==='x'.repeat(5*1024*1024) && Array.isArray(s.types) && s.types.length===types.length && types.every((v,i)=>Object.is(v,s.types[i])) && Object.hasOwn(s,'') && s['']===null && !Object.hasOwn(s,'nul-key\0end') && s['nul-key']==='nul-value\0end' && Object.hasOwn(s,'__proto__') && s.__proto__.safe===true))throw Error('synthetic fixture mismatch');
return chrome.storage.local.set(old?{workerStarts:s.workerStarts+1}:{workerStarts:1,payload:{unicode:'中文🍀',nested:[true,null,1.5,[]],nul:'a\0b'},bulk:'x'.repeat(5*1024*1024),types,['']:null,['nul-key\0end']:'nul-value\0end',['__proto__']:{safe:true}});
}).then(()=>fetch(')js") + endpoint + path + "')).catch(()=>{});\n";
    return "chrome.storage.local.get('" + key + "').then(s=>chrome.storage.local.set({'" + key + "':(s['" + key + "']||0)+1}))" +
      ".then(()=>fetch('" + endpoint + path + "')).catch(()=>{});\n";
  };
  const std::pair<std::string, std::string> files[] = {
    {"manifest.json", "{\"manifest_version\":3,\"name\":\"StarryFish synthetic storage guard\",\"version\":\"1.0\",\"permissions\":[\"storage\"],\"host_permissions\":[\"http://127.0.0.1/*\"],\"background\":{\"service_worker\":\"worker.js\"}}\n"},
    {"control.html", "<!doctype html><title>Synthetic storage guard</title><script src=page.js></script>\n"},
    {"worker.js", script("workerStarts", "/worker")}, {"page.js", script("pageStarts", "/page")}};
  for (const auto& [name, bytes] : files) {
    if (resume) { if (extension.Read(name) != bytes) throw starryfish::mac::StorageFailure(); }
    else extension.CreateFile(name, bytes);
  }
  if (extension.Entries().size() != 4) throw starryfish::mac::StorageFailure();
}
CefRefPtr<CefApp> MakeStorageGuardProbe(const std::string& extension, const std::string& id, bool guarded) { return new App(extension, id, guarded); }
void CloseStorageGuardProbe() { if (active) active->GetHost()->CloseBrowser(true); }
int StorageGuardExitCode() { return result; }
