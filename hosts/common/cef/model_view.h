#pragma once
#include "include/cef_browser.h"
#include "include/cef_devtools_message_observer.h"
#include "model_canvas_policy.h"
#include "model_socket.h"
#include <chrono>
#include <functional>

namespace starryfish::cef {
// Only the owner decides whether both exact documents remain eligible.
// Requests cannot select a browser, origin, method or arbitrary script.
class ModelView : public CefDevToolsMessageObserver {
 public:
  ModelView(CefRefPtr<CefBrowser> game, CefRefPtr<CefBrowser> tarou, std::function<bool()> current);
  bool Start();
  bool Poll();
  void Stop();
  void OnDevToolsAgentDetached(CefRefPtr<CefBrowser>) override { failed_ = true; }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int, bool, const void*, size_t) override;
 private:
  using Clock = std::chrono::steady_clock;
  enum class Task { Metrics, Idle, Capture, Press, Hold, Release };
  struct Pane {
    CefRefPtr<CefBrowser> browser;
    CefRefPtr<CefRegistration> registration;
    int pending = 0;
    std::string image;
  };
  bool Current() const;
  int Send(Pane& pane, const char* method, CefRefPtr<CefDictionaryValue> params);
  int Mouse(bool pressed);
  void ReleasePress();
  void Command(const std::string&);
  void Complete();
  posix::ModelSocket socket_;
  Pane panes_[2];
  std::function<bool()> current_;
  Task task_ = Task::Metrics;
  model::Observation observation_;
  Clock::time_point deadline_, release_, valid_until_;
  uint64_t ticket_ = 0;
  double x_ = 0, y_ = 0;
  int hold_ = 0;
  bool failed_ = false, pressed_ = false, sending_ = false;
  IMPLEMENT_REFCOUNTING(ModelView);
};
}
