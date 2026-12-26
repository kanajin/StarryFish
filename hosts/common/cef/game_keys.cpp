#include "game_keys.h"
#include "embedded_scripts.h"
#include "gbf_policy.h"
#include "skill_cooldown_model.h"
#include "include/cef_parser.h"
#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include <chrono>

namespace starryfish::cef {
namespace {
uint64_t Now() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}
std::string Quote(const std::string& key) {
  auto value = CefValue::Create();
  value->SetString(key);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT);
}
double Number(CefRefPtr<CefDictionaryValue> value, const char* key) {
  if (value->GetType(key) == VTYPE_DOUBLE) return value->GetDouble(key);
  if (value->GetType(key) == VTYPE_INT) return value->GetInt(key);
  return -1;
}
}
bool GameKeys::Surface::Same(const Surface& other) const {
  const auto& a = viewport;
  const auto& b = other.viewport;
  return origin_x == other.origin_x && origin_y == other.origin_y &&
      cursor_x == other.cursor_x && cursor_y == other.cursor_y &&
      a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height &&
      a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}
GameKeys::GameKeys(CefRefPtr<CefBrowser> browser, Read read, Send send)
    : browser_(browser), read_(std::move(read)), send_(std::move(send)) {
  const auto frame = browser_->GetMainFrame();
  if (!frame || !frame->IsValid() || !frame->IsMain()) { Cancel(); return; }
  url_ = frame->GetURL();
  frame_ = frame->GetIdentifier();
  if (url_.size() > 8192 || !gbrowser::IsGbfPageUrl(url_) || gbrowser::IsGbfLoginUrl(url_)) {
    Cancel(); return;
  }
  surface_ = read_();
  if (!surface_) { Cancel(); return; }
  registration_ = browser_->GetHost()->AddDevToolsMessageObserver(this);
  if (!registration_) Cancel();
}
void GameKeys::Cancel() {
  pending_ = 0;
  queue_.Clear();
  read_ = {};
  send_ = {};
  browser_ = nullptr;
  registration_ = nullptr;
}
bool GameKeys::Current() const {
  if (!browser_ || !browser_->IsValid() || browser_->IsLoading() || sequence_.Expired(Now())) return false;
  auto frame = browser_->GetMainFrame();
  if (!frame || !frame->IsMain() || !frame->IsValid() || frame->GetURL() != url_ ||
      frame->GetIdentifier() != frame_) return false;
  auto actual = read_();
  return surface_ && actual && surface_->Same(*actual);
}
bool GameKeys::Push(unsigned mask) {
  if (!browser_ || !mask || mask >= (1u << gbrowser::characters::kCount) ||
      (!(mask & (1u << 4)) && gbrowser::cooldown::BattleRoute(url_).empty())) return false;
  if (!queue_.Push(mask)) return false;
  if (!mask_) { Next(); Schedule(0); }
  return true;
}
void GameKeys::Next() {
  if (!(mask_ = queue_.Pop())) { Cancel(); return; }
  sequence_ = {};
  sequence_.started = Now();
  sequence_.allow_confirmation = (mask_ & (1u << 17)) != 0;
  motion_ = {};
  locked_.clear();
}
void GameKeys::Schedule(int delay) {
  if (!CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<GameKeys> self) { self->Poll(); },
                                                   CefRefPtr<GameKeys>(this)), delay)) Cancel();
}
void GameKeys::Poll() {
  if (!Current()) { Cancel(); return; }
  if (!pending_) {
    auto params = CefDictionaryValue::Create();
    params->SetBool("returnByValue", true);
    params->SetBool("awaitPromise", false);
    params->SetString("expression", std::string(kCharacterShortcutScript) + "(" + Quote(url_) + "," +
        std::to_string(mask_) + "," + std::to_string(sequence_.phase) + "," + Quote(locked_) + ")");
    pending_ = browser_->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", params);
    if (pending_ <= 0) { Cancel(); return; }
  }
  // Keep the timeout active even when a renderer never replies. Never overlap
  // two reads, and require another DOM observation after native pointer motion.
  Schedule(motion_.active ? 10 : 32);
}
void GameKeys::OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser, int id, bool success,
                                      const void* data, size_t size) {
  if (!browser_ || !pending_ || id != pending_ || !browser_->IsSame(browser)) return;
  if (!success || !data || !size || size > 2048) { Cancel(); return; }
  CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<GameKeys> self, int result, std::string bytes) {
    self->Result(result, bytes);
  }, CefRefPtr<GameKeys>(this), id, std::string(static_cast<const char*>(data), size)));
}
void GameKeys::Result(int id, const std::string& bytes) {
  if (!browser_ || id != pending_) return;
  pending_ = 0;
  if (!Current()) { Cancel(); return; }
  auto response = CefParseJSON(bytes, JSON_PARSER_RFC);
  auto root = response && response->GetType() == VTYPE_DICTIONARY ? response->GetDictionary() : nullptr;
  auto result = root && !root->HasKey("exceptionDetails") ? root->GetDictionary("result") : nullptr;
  auto data = result ? result->GetDictionary("value") : nullptr;
  if (!data || data->GetType("action") != VTYPE_INT) { Cancel(); return; }
  const int action = data->GetInt("action");
  if (action == 5 && mask_ == (1u << 4)) {
    auto target = browser_; Cancel(); target->Reload(); return;
  }
  if (action == 4) { Next(); return; }
  if (action == 1 && !motion_.active) { sequence_.previous_action = 0; return; }
  if (action != 2 && action != 3 && action != 6) { Cancel(); return; }
  const auto key = data->GetString("context").ToString();
  if (key.empty() || key.size() > 48 || (!locked_.empty() && key != locked_)) { Cancel(); return; }
  locked_ = key;
  int x, y;
  if (!surface_->viewport.Target(Number(data, "x"), Number(data, "y"), Number(data, "width"),
                                 Number(data, "height"), Number(data, "scale"), x, y)) { Cancel(); return; }
  auto advanced = sequence_;
  if (!advanced.Click(action, x, y)) {
    if (motion_.active) { Cancel(); return; }
    sequence_ = advanced;
    return;
  }
  const auto now = Now();
  if (!motion_.active) {
    motion_.Begin(surface_->cursor_x, surface_->cursor_y, x, y, now,
        static_cast<unsigned>(std::chrono::steady_clock::now().time_since_epoch().count()));
  }
  if (motion_.to_x != x || motion_.to_y != y) { Cancel(); return; }
  const bool arrived = surface_->cursor_x == x && surface_->cursor_y == y && motion_.Done(now);
  const auto point = motion_.At(now == motion_.started ? now + motion_.duration / 2 : now);
  const auto px = static_cast<int>(std::lround(point[0])), py = static_cast<int>(std::lround(point[1]));
  if (!send_(*surface_, px, py, arrived)) { Cancel(); return; }
  surface_->cursor_x = px;
  surface_->cursor_y = py;
  if (arrived) { sequence_ = advanced; motion_ = {}; }
}
}  // namespace starryfish::cef
