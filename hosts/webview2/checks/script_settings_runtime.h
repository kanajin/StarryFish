#pragma once

// Runs inside the isolated WebView2 check executable, reusing its hidden Runtime and message pump.
struct ScriptSettingsFixture {
  Runtime runtime;
  ComPtr<ICoreWebView2Profile7> profile;
  std::wstring settings;
  unsigned ready_messages = 0, changed = 0, unavailable = 0;
  EventRegistrationToken web_message{}, request{};

  explicit ScriptSettingsFixture(const std::filesystem::path& root) : runtime(root / L"Runtime", false, false) {
    ComPtr<ICoreWebView2_13> v13; Check(runtime.core.As(&v13));
    ComPtr<ICoreWebView2Profile> base; Check(v13->get_Profile(&base)); Check(base.As(&profile));
    for (auto filter : {L"https://*", L"http://*"})
      Check(runtime.core->AddWebResourceRequestedFilter(filter, COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL));
    Check(runtime.core->add_WebResourceRequested(Callback<ICoreWebView2WebResourceRequestedEventHandler>(
      [this](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
        static constexpr char html[] = "<!doctype html><head><script>window.bAtHead=window.bCount||0;"
            "window.tAtHead=window.tCount||0</script></head><body><p id=end>synthetic</p></body>";
        ComPtr<IStream> stream; stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(html), sizeof(html) - 1));
        ComPtr<ICoreWebView2WebResourceResponse> response;
        auto result = runtime.environment->CreateWebResourceResponse(stream.Get(), 200, L"OK",
            L"Content-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\nContent-Security-Policy: default-src 'none'; script-src 'unsafe-inline'", &response);
        return FAILED(result) ? result : args->put_Response(response.Get());
      }).Get(), &request));
    Check(runtime.core->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(
      [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
        LPWSTR source = nullptr, value = nullptr;
        if (SUCCEEDED(args->get_Source(&source)) && source && source == settings &&
            SUCCEEDED(args->TryGetWebMessageAsString(&value)) && value) {
          if (wcscmp(value, L"gbrowser:scripts-ready") == 0) ++ready_messages;
          if (wcscmp(value, L"gbrowser:scripts-changed") == 0) ++changed;
          if (wcscmp(value, L"gbrowser:scripts-unavailable") == 0) ++unavailable;
        }
        CoTaskMemFree(value); CoTaskMemFree(source); return S_OK;
      }).Get(), &web_message));
  }
  ~ScriptSettingsFixture() {
    runtime.core->remove_WebMessageReceived(web_message); runtime.core->remove_WebResourceRequested(request);
  }
  std::wstring Add(const std::filesystem::path& directory) {
    bool done = false; HRESULT result = E_FAIL;
    ComPtr<ICoreWebView2BrowserExtension> extension;
    Check(profile->AddBrowserExtension(directory.c_str(), Callback<ICoreWebView2ProfileAddBrowserExtensionCompletedHandler>(
      [&](HRESULT hr, ICoreWebView2BrowserExtension* value) -> HRESULT { result = hr; extension = value; done = true; return S_OK; }).Get()));
    Pump([&] { return done; }); Check(result); Require(static_cast<bool>(extension));
    BOOL enabled = FALSE; Check(extension->get_IsEnabled(&enabled)); Require(enabled != FALSE);
    LPWSTR value = nullptr; Check(extension->get_Id(&value)); Require(value != nullptr);
    std::wstring id(value); CoTaskMemFree(value); settings = L"chrome-extension://" + id + L"/status.html"; return id;
  }
  void Reuse(const std::wstring& id) {
    bool done = false; HRESULT result = E_FAIL; ComPtr<ICoreWebView2BrowserExtensionList> list;
    Check(profile->GetBrowserExtensions(Callback<ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler>(
      [&](HRESULT hr, ICoreWebView2BrowserExtensionList* value) -> HRESULT { result = hr; list = value; done = true; return S_OK; }).Get()));
    Pump([&] { return done; }); Check(result);
    UINT32 count = 0; Check(list->get_Count(&count));
    for (UINT32 i = 0; i < count; ++i) {
      ComPtr<ICoreWebView2BrowserExtension> extension; Check(list->GetValueAtIndex(i, &extension));
      LPWSTR value = nullptr; Check(extension->get_Id(&value)); bool found = value && id == value; CoTaskMemFree(value);
      if (!found) continue;
      BOOL enabled = FALSE; Check(extension->get_IsEnabled(&enabled));
      if (!enabled) throw std::runtime_error("Existing script extension became disabled");
      settings = L"chrome-extension://" + id + L"/status.html"; return;
    }
    throw std::runtime_error("Previous script extension missing");
  }
  void Navigate(const std::wstring& url) {
    bool done = false; BOOL success = FALSE; EventRegistrationToken token{};
    Check(runtime.core->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
      [&](ICoreWebView2* view, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
        LPWSTR source = nullptr; view->get_Source(&source);
        if (source && source == url) { args->get_IsSuccess(&success); done = true; } CoTaskMemFree(source); return S_OK;
      }).Get(), &token));
    Check(runtime.core->Navigate(url.c_str())); Pump([&] { return done; });
    Check(runtime.core->remove_NavigationCompleted(token)); Require(success != FALSE);
  }
  bool Evaluate(const std::wstring& expression) {
    JsonObject params; params.Insert(L"expression", JsonValue::CreateStringValue(expression));
    params.Insert(L"awaitPromise", JsonValue::CreateBooleanValue(true)); params.Insert(L"returnByValue", JsonValue::CreateBooleanValue(true));
    bool done = false; HRESULT result = E_FAIL; std::wstring json;
    Check(runtime.core->CallDevToolsProtocolMethod(L"Runtime.evaluate", params.Stringify().c_str(),
      Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>([&](HRESULT hr, LPCWSTR text) -> HRESULT {
        result = hr; json = text ? text : L""; done = true; return S_OK;
      }).Get()));
    Pump([&] { return done; }); Check(result);
    const auto reply = JsonObject::Parse(json);
    if (reply.HasKey(L"exceptionDetails")) throw std::runtime_error("Isolated script check expression threw");
    return reply.GetNamedObject(L"result").GetNamedBoolean(L"value");
  }
  void OpenSettings() {
    auto before = ready_messages, failures = unavailable;
    Navigate(settings);
    const auto start = GetTickCount64();
    Pump([&] { return ready_messages > before || unavailable > failures || GetTickCount64() - start > 15000; });
    if (unavailable > failures) throw std::runtime_error("Hidden settings page reported worker/registration unavailable");
    if (ready_messages == before) throw std::runtime_error("Hidden settings page did not send ready");
    Require(Evaluate(L"['bookmarks','translation'].every(id => document.getElementById(id)?.disabled === false)"));
  }
  void Click(const wchar_t* id) {
    OpenSettings(); auto previous = changed;
    Require(Evaluate(std::wstring(L"(document.getElementById('") + id + L"').click(), true)"));
    Pump([&] { return changed > previous; });
  }
  void State(bool bookmarks, bool translation) {
    const std::wstring b = bookmarks ? L"true" : L"false", t = translation ? L"true" : L"false";
    OpenSettings();
    Require(Evaluate(L"document.getElementById('bookmarks').checked === " + b +
        L" && document.getElementById('translation').checked === " + t));
    Require(Evaluate(L"chrome.scripting.getRegisteredContentScripts().then(items => { const ids = items.map(x=>x.id).sort();"
        L" const expected = [...(" + b + L" ? ['starryfish-bookmarks'] : []), ...(" + t +
        L" ? ['starryfish-translation','starryfish-translation-bridge','starryfish-translation-api'] : [])].sort();"
        L" return JSON.stringify(ids) === JSON.stringify(expected); })"));
    for (auto url : {L"https://game.granbluefantasy.jp/synthetic", L"https://gbf.game.mbga.jp/synthetic"}) {
      Navigate(url);
      Require(Evaluate(L"window.bAtHead === Number(" + b + L") && (window.bCount || 0) === Number(" + b +
          L") && window.tAtHead === 0 && (window.tCount || 0) === Number(" + t +
          L") && Boolean(window.tAtEnd) === " + t + L" && (typeof GM_xmlhttpRequest === 'function') === " + t +
          L" && !window.legacyScript"));
    }
    std::cout << "PASS actual injection bookmarks=" << bookmarks << " translation=" << translation << "\n" << std::flush;
  }
};

void CheckScriptSettings(const std::filesystem::path& root) {
  auto extension = root / L"Scripts"; std::filesystem::create_directory(extension);
  { std::ofstream(extension / L"manifest.json") << R"({"manifest_version":3,"name":"StarryFish 内置书签与汉化","version":"1.0.2","content_scripts":[{"matches":["https://game.granbluefantasy.jp/*"],"js":["legacy.js"],"run_at":"document_start","world":"MAIN"}]})";
    std::ofstream(extension / L"legacy.js") << "window.legacyScript = true;";
    std::ofstream(extension / L"status.html") << "<!doctype html><title>Legacy fixture</title>"; }
  std::wstring id;
  {
    std::cout << "STEP legacy script extension\n" << std::flush;
    ScriptSettingsFixture old(root); id = old.Add(extension); old.Navigate(old.settings);
    Require(old.Evaluate(L"(localStorage.setItem('upgradeFixture','previous'), true)"));
    old.Navigate(L"https://game.granbluefantasy.jp/synthetic"); Require(old.Evaluate(L"window.legacyScript === true"));
  }
  std::array<wchar_t, MAX_PATH> executable{}; Require(GetModuleFileNameW(nullptr, executable.data(), MAX_PATH) != 0);
  const auto packaged = std::filesystem::path(executable.data()).parent_path() / L"Scripts";
  std::filesystem::copy(packaged, extension, std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing);
  // Instrument the two network-capable vendor payloads in this private fixture. Keep all
  // production worker, bridge, settings, registration metadata and run_at/world choices.
  std::ofstream(extension / L"gbf-bookmark.js") << "window.bCount=(window.bCount||0)+1;";
  std::ofstream(extension / L"gbf-translation.js") << "window.tCount=(window.tCount||0)+1;window.tAtEnd=!!document.getElementById('end');";
  {
    std::cout << "STEP upgrade to product settings and dynamic registrations\n" << std::flush;
    ScriptSettingsFixture upgraded(root); upgraded.Reuse(id); Require(upgraded.Add(extension) == id);
    upgraded.OpenSettings(); Require(upgraded.Evaluate(L"localStorage.getItem('upgradeFixture') === 'previous'"));
    upgraded.State(true, true);
    upgraded.Click(L"translation"); upgraded.State(true, false);
    upgraded.Click(L"bookmarks"); upgraded.State(false, false);
    upgraded.Click(L"translation"); upgraded.State(false, true);
  }
  {
    ScriptSettingsFixture restarted(root); restarted.Reuse(id);
    // Check persistent injection on the first document, before the settings page can repair registration.
    restarted.Navigate(L"https://game.granbluefantasy.jp/synthetic");
    Require(restarted.Evaluate(L"window.bAtHead === 0 && window.tAtHead === 0 && window.tCount === 1 && window.tAtEnd"));
    restarted.State(false, true);
    std::cout << "PASS same-path upgrade, settings controls and cold restart without reinstall\n";
  }
}
