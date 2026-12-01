#include "gbf_policy.h"
#include "gbf_policy_rules.h"
#include "core.h"
#include "extension_page.h"
#include <algorithm>
#include <string_view>

namespace gbrowser {
using namespace policy_detail;
namespace {
bool DiagnosticWebRequest(const std::string& url, const std::string& method,
    const std::string& initiator, bool navigation, const GbfFrameScope& scope) {
  if (!IsBrowserNetworkUrl(url) || method.empty() || method.size() > 32 ||
      !std::all_of(method.begin(), method.end(), [](char c) { return c >= 'A' && c <= 'Z'; }) ||
      initiator.compare(0, 19, "chrome-extension://") == 0) return false;
  // Workers without a CefFrame need an ordinary web initiator. An opaque
  // request gains no capability without a live complete browser-frame chain.
  if (!scope.count) return IsBrowserNetworkUrl(initiator);
  if (!scope.complete || scope.count > scope.urls.size() || scope.subframe != (scope.count > 1)) return false;
  for (size_t i = 0; i < scope.count; ++i) {
    const auto& current = scope.urls[i];
    if (IsBrowserNetworkUrl(current)) continue;
    // A fresh normal page/child may not yet have its target URL. This cannot
    // make a Chrome/extension/probe parent or an unbound resource ordinary.
    if (i == 0 && navigation && method == "GET" &&
        (current.empty() || current == "about:blank" || current == GbfPreparationUrl() || current == DevelopmentHomeUrl())) continue;
    return false;
  }
  return true;
}
}

namespace {
enum class HelperRole { None, Tarou, Arcarum };
HelperRole FixedHelperRole(const ExtensionPage& page) {
  const auto& url = page.url();
  const auto offset = url.find('/', 19);
  if (page.target() || offset == std::string::npos) return HelperRole::None;
  const auto entry = std::string_view(url).substr(offset);
  if (entry == "/src/views/sidePanel/main.html") return HelperRole::Tarou;
  if (entry == "/src/panel/index.html") return HelperRole::Arcarum;
  return HelperRole::None;
}
}
ContextResourcePolicy::ContextResourcePolicy(RunMode mode) : mode_(mode) {}
void ContextResourcePolicy::Publish(std::vector<std::shared_ptr<const ExtensionPage>> checked) {
  std::lock_guard<std::mutex> held(mutex_);
  components_ = std::move(checked); published_ = true; ready_ = true; acgpower_confirmed_ = false;
  login_popups_.clear();
}
bool ContextResourcePolicy::IncludeCheckedHelper(std::shared_ptr<const ExtensionPage> checked,
    const std::string& profile, const std::filesystem::path& cache) {
  if (!checked || !checked->MatchesProfile(profile, cache)) return false;
  const auto role = FixedHelperRole(*checked);
  if (role == HelperRole::None) return false;
  std::lock_guard<std::mutex> held(mutex_);
  if (!IsGbfMode(mode_) || !published_ || !ready_ || !acgpower_confirmed_) return false;
  for (const auto& existing : components_) {
    if (!existing->MatchesProfile(profile, cache)) return false;
    if (existing->url() == checked->url()) return true;
  }
  // Assemble before committing: allocation failure keeps the previous policy.
  // The UI rechecked unique enabled source selection; retaining an old role's
  // origin here would let a stale source outlive that explicit user choice.
  auto next = components_;
  next.erase(std::remove_if(next.begin(), next.end(), [&](const auto& page) {
    return FixedHelperRole(*page) == role;
  }), next.end());
  if (next.size() >= 8) return false;
  next.push_back(std::move(checked));
  components_.swap(next);
  return true;
}
void ContextResourcePolicy::Suspend() {
  std::lock_guard<std::mutex> held(mutex_); ready_ = false; login_popups_.clear();
}
void ContextResourcePolicy::Resume() {
  std::lock_guard<std::mutex> held(mutex_); ready_ = published_;
}
void ContextResourcePolicy::AcgpowerConfirmed(bool confirmed) {
  std::lock_guard<std::mutex> held(mutex_); acgpower_confirmed_ = confirmed && ready_ && published_;
  if (!acgpower_confirmed_) login_popups_.clear();
}
bool ContextResourcePolicy::NetworkReady() const {
  std::lock_guard<std::mutex> held(mutex_);
  return IsGbfMode(mode_) && ready_ && acgpower_confirmed_;
}
bool ContextResourcePolicy::RegisterLoginPopup(int child, int opener, const std::string& source, const std::string& initial) {
  std::lock_guard<std::mutex> held(mutex_);
  if (!IsGbfMode(mode_) || !ready_ || !acgpower_confirmed_ || child <= 0 || opener <= 0 || child == opener ||
      !IsGbfLoginBridgeStart(source, initial) || login_popups_.size() >= 64) return false;
  return login_popups_.emplace(child, LoginPopup{opener, LoginRedirect(source, initial)}).second;
}
bool ContextResourcePolicy::BeginLoginBridge(int child, const std::string& source, const std::string& target,
    const std::string& method, int status, bool navigation, bool main, bool download) {
  std::lock_guard<std::mutex> held(mutex_);
  const auto found = login_popups_.find(child);
  if (!IsGbfMode(mode_) || !ready_ || !acgpower_confirmed_ || found == login_popups_.end() ||
      !found->second.redirect.Begin(source, target, method, status, navigation, main, download)) return false;
  return true;
}
bool ContextResourcePolicy::AllowsLoginBridge(int child, const std::string& target, const std::string& method,
    bool navigation, bool main, bool download) const {
  std::lock_guard<std::mutex> held(mutex_);
  const auto found = login_popups_.find(child);
  return IsGbfMode(mode_) && ready_ && acgpower_confirmed_ && found != login_popups_.end() &&
      found->second.redirect.Allows(target, method, navigation, main, download);
}
void ContextResourcePolicy::CompleteLoginBridge(int child, const std::string& source) {
  std::lock_guard<std::mutex> held(mutex_);
  const auto found = login_popups_.find(child);
  if (found != login_popups_.end() && found->second.redirect.Completed(source)) login_popups_.erase(found);
}
void ContextResourcePolicy::LoginNavigation(int browser, const std::string& url, bool redirect) {
  std::lock_guard<std::mutex> held(mutex_);
  for (auto it = login_popups_.begin(); it != login_popups_.end();) {
    if (it->second.opener == browser || (it->first == browser && !it->second.redirect.Navigation(url, redirect)))
      it = login_popups_.erase(it);
    else ++it;
  }
}
void ContextResourcePolicy::ReleaseLoginBrowser(int browser) {
  std::lock_guard<std::mutex> held(mutex_);
  for (auto it = login_popups_.begin(); it != login_popups_.end();) {
    if (it->first == browser || it->second.opener == browser) it = login_popups_.erase(it);
    else ++it;
  }
}
bool ContextResourcePolicy::Allows(const std::string& url, const std::string& method,
    const std::string& initiator, bool navigation, bool download, const GbfFrameScope& scope) const {
  if (IsOfflineResourceUrl(url, initiator, navigation, download)) return true;
  if (!IsGbfMode(mode_) || download) return false;
  if (url == GbfPreparationUrl()) return navigation && method == "GET";
  std::lock_guard<std::mutex> held(mutex_);
  if (!ready_) return false;
  // User-requested, explicit opt-in diagnostic capability. The normal fixed
  // mode still uses the narrow rules below. Never grant download/protocol,
  // extension-document or synthetic-probe access through this web branch.
  if (OpenNetworkDiagnostic() && acgpower_confirmed_ &&
      DiagnosticWebRequest(url, method, initiator, navigation, scope)) return true;
  // The fixed SDK resources own a narrower frame capability than the general
  // asset rule. A rejected SDK request must not fall back to that broader rule.
  if (IsGbfLoginSupportUrl(url)) return acgpower_confirmed_ &&
      IsGbfLoginSupportRequest(url, method, initiator, navigation, download, scope);
  if (acgpower_confirmed_ && IsGbfResourceUrl(url, method, initiator, navigation, download)) return true;
  if (acgpower_confirmed_ && IsGbfCaptchaRequest(url, method, initiator, navigation, download, scope)) return true;
  if (navigation) return false;  // Controller pages need their own exact capability.
  for (const auto& component : components_) {
    const auto origin = component->url().substr(0, component->url().find('/', 19));
    const auto role = FixedHelperRole(*component);
    const bool tarou = role == HelperRole::Tarou;
    const bool arcarum = role == HelperRole::Arcarum;
    // The original manifests expose precisely these two injection scripts to
    // game pages. Other extension assets stay private to their own origin;
    // Chromium still enforces registration, host permissions, WAR and CSP.
    const auto injection = tarou ? origin + "/inject.js" : origin + "/src/content/inject.js";
    // Both original content scripts append their own exact extensionId. Do
    // not accept arbitrary query parameters or another component's identity.
    const bool game_injection = (tarou || arcarum) && Game(HttpsHost(initiator)) &&
        (url == injection || url == injection + "?extensionId=" + origin.substr(19));
    if (component->AllowsAsset(url) && method == "GET" && (initiator == origin || game_injection)) return true;
    // Neither game helper needs to write login endpoints. ZeroOmega has no
    // game network capability through the application request policy.
    const auto destination = HttpsHost(url);
    if (acgpower_confirmed_ && (tarou || arcarum) && initiator == origin &&
        (method == "GET" || method == "HEAD") &&
        (Game(destination) || destination == "prd-game-a-granbluefantasy.akamaized.net")) return true;
    if (acgpower_confirmed_ && tarou && initiator == origin && TarouCloudApi(url, method)) return true;
    if (acgpower_confirmed_ && tarou && initiator == origin && TarouIconData(url, method)) return true;
    // Only the pinned original ZeroOmega options origin may fetch this PAC.
    // This is not general loopback access and does not parse/execute PAC here.
    if (initiator == origin && component->url() == origin + "/options.html" &&
        method == "GET" && url == "http://127.0.0.1:8123/proxy.pac") return true;
  }
  return false;
}
}
