#pragma once
#include "skill_cooldown_model.h"
#include "shell_model.h"
#include "window_pointer.h"
#include "include/views/cef_window.h"
#include "include/views/cef_label_button.h"
#include "include/views/cef_overlay_controller.h"
#include <array>
#include <chrono>

namespace starryfish::linux_host {
class CooldownStrip {
 public:
  void Attach(CefRefPtr<CefWindow> window, CefRefPtr<CefButtonDelegate> delegate, int close);
  void Detach();
  void Layout(shell::Rect region);
  void Render(const gbrowser::cooldown::Snapshot& snapshot, bool secondary, bool dark);
  bool PointerEvent(Pointer pointer, bool pressed);
  bool Covers(int x, int y) const {
    return overlay_ && overlay_->IsValid() && x >= x_ && y >= y_ && x < x_ + width_ && y < y_ + height_;
  }
  void CancelDrag() { drag_ = 0; }
 private:
  void Place();
  CefRefPtr<CefPanel> panel_;
  CefRefPtr<CefOverlayController> overlay_;
  std::array<CefRefPtr<CefLabelButton>, 19> cells_{};
  shell::Rect region_{};
  int drag_ = 0, x_ = -1, y_ = -1, percent_ = 100;
  int down_x_ = 0, down_y_ = 0, old_x_ = 0, old_y_ = 0, old_scale_ = 100;
  int width_ = 0, height_ = 0, old_width_ = 0, old_height_ = 0;
  std::chrono::steady_clock::time_point last_resize_{};
};
}
