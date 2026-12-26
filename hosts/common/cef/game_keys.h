#pragma once
#include "game_shortcuts.h"
#include "include/cef_browser.h"
#include "include/cef_keyboard_handler.h"
#include "include/cef_devtools_message_observer.h"
#include <functional>
#include <optional>

namespace starryfish::cef {
// Physical pixels relative to the host window. A native adapter is responsible
// for OS focus, obstruction, motion and button dispatch. No renderer input API.
class GameKeys final : public CefDevToolsMessageObserver {
 public:
  struct Surface {
    gbrowser::characters::Viewport viewport;
    int origin_x, origin_y, cursor_x, cursor_y;
    // Cocoa cursor locations use screen points even on a Retina backing store.
    int pixels_per_step = 1;
    bool Same(const Surface& other) const;
  };
  using Read = std::function<std::optional<Surface>()>;
  using Send = std::function<bool(const Surface&, int x, int y, bool click)>;
  GameKeys(CefRefPtr<CefBrowser> browser, Read read, Send send);
  bool Push(unsigned mask);
  void Cancel();
  bool running() const { return browser_ != nullptr; }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int, bool, const void*, size_t) override;
  void OnDevToolsAgentDetached(CefRefPtr<CefBrowser>) override { Cancel(); }
 private:
  void Next();
  void Schedule(int delay);
  void Poll();
  void Result(int id, const std::string& bytes);
  bool Current() const;
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<CefRegistration> registration_;
  Read read_;
  Send send_;
  std::optional<Surface> surface_;
  std::string url_, frame_, locked_;
  gbrowser::characters::InputQueue queue_;
  gbrowser::characters::Sequence sequence_;
  gbrowser::characters::Motion motion_;
  unsigned mask_ = 0;
  int pending_ = 0;
  IMPLEMENT_REFCOUNTING(GameKeys);
};

// One queue per foreground window. Hosts provide only their native geometry
// and pointer operations, never a saved click target.
class GameKeyRouter {
 public:
  bool OnKey(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event,
             const gbrowser::characters::Bindings& bindings, GameKeys::Read read, GameKeys::Send send);
  bool Owns(int browser) const { return active_ && owner_ == browser; }
  void Cancel();
 private:
  CefRefPtr<GameKeys> active_;
  int owner_ = 0;
};
}  // namespace starryfish::cef
