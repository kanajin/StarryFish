#include "cooldown_strip.h"
#include "skill_overlay_geometry.h"
#include <algorithm>

namespace starryfish::linux_host {
void CooldownStrip::Attach(CefRefPtr<CefWindow> window, CefRefPtr<CefButtonDelegate> delegate, int close) {
  if (overlay_) return;
  panel_ = CefPanel::CreatePanel(nullptr);
  for (size_t i = 0; i < cells_.size(); ++i) {
    auto cell = CefLabelButton::CreateLabelButton(delegate, "");
    cell->SetID(i == 17 ? close : -1);
    cell->SetFocusable(false);
    cell->SetEnabled(i == 17);
    cell->SetMinimumSize({0, 0});
    cell->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
    cell->SetInkDropEnabled(false);
    panel_->AddChildView(cell);
    cells_[i] = cell;
  }
  cells_[17]->SetText("×");
  cells_[17]->SetAccessibleName("关闭技能 CD");
  cells_[17]->SetVisible(false);
  cells_[18]->SetText("◢");
  overlay_ = window->AddOverlayView(panel_, CEF_DOCKING_MODE_CUSTOM, false);
  Place();
}
void CooldownStrip::Detach() {
  drag_ = 0;
  if (overlay_ && overlay_->IsValid()) overlay_->Destroy();
  overlay_ = nullptr;
  panel_ = nullptr;
  cells_ = {};
}
void CooldownStrip::Layout(shell::Rect region) {
  region_ = region;
  Place();
}
void CooldownStrip::Place() {
  if (!overlay_ || !overlay_->IsValid() || region_.width <= 0 || region_.height <= 0) return;
  using namespace gbrowser::cooldown;
  const int dpi = static_cast<int>(FittedDpi(96, percent_, region_.width, region_.height));
  const auto px = [dpi](int value) { return (value * dpi + 48) / 96; };
  width_ = px(kStripWidth);
  height_ = px(kStripHeight);
  if (x_ < 0) { x_ = region_.x + 16; y_ = region_.y + 16; }
  x_ = std::clamp(x_, region_.x, region_.x + std::max(0, region_.width - width_));
  y_ = std::clamp(y_, region_.y, region_.y + std::max(0, region_.height - height_));
  overlay_->SetBounds({x_, y_, width_, height_});
  for (auto& cell : cells_) cell->SetFontList("sans-serif, " + std::to_string(px(14)) + "px");
  cells_[0]->SetBounds({0, 0, px(44), height_});
  for (int i = 0; i < 16; ++i)
    cells_[i+1]->SetBounds({px(44 + 26*i + 6*(i/4)), px(8), px(25), px(38)});
  cells_[17]->SetBounds({px(478), 0, px(22), px(24)});
  cells_[18]->SetBounds({px(478), px(30), px(22), px(24)});
  overlay_->SetVisible(true);
}
void CooldownStrip::Render(const gbrowser::cooldown::Snapshot& snapshot, bool secondary, bool dark) {
  if (!panel_) return;
  const auto colors = shell::BluePalette(dark);
  panel_->SetBackgroundColor(colors.background);
  cells_[0]->SetText(secondary ? "副窗" : "主窗");
  for (int i = 0; i < 19; ++i) {
    int value = -2;
    if (i && i <= 16) {
      value = snapshot.cells[(i-1)/4][(i-1)%4];
      cells_[i]->SetText(value == -2 ? "?" : value == -1 ? "×" : std::to_string(value));
    }
    cells_[i]->SetBackgroundColor(value == 0 ? colors.accent : colors.surface);
    cells_[i]->SetTextColor(CEF_BUTTON_STATE_DISABLED, value == 0 ? colors.surface : colors.ink);
    cells_[i]->SetEnabledTextColors(colors.ink);
  }
}
bool CooldownStrip::PointerEvent(Pointer pointer, bool pressed) {
  if (!overlay_ || !overlay_->IsValid()) return false;
  const int x = pointer.x - x_, y = pointer.y - y_;
  const bool inside = x >= 0 && y >= 0 && x < width_ && y < height_;
  cells_[17]->SetVisible(inside && x > width_ * 4 / 5);
  if (!pointer.left) drag_ = 0;
  if (inside && pressed) {
    const bool edge = x > width_ * 477 / 500;
    if (edge && y < height_ / 2) return true;
    if (edge) {
      const auto now = std::chrono::steady_clock::now();
      if (now - last_resize_ < std::chrono::milliseconds(350)) {
        percent_ = 100; last_resize_ = {}; Place(); return true;
      }
      last_resize_ = now;
    }
    drag_ = edge ? 2 : 1;
    old_x_ = x_; old_y_ = y_; old_scale_ = percent_;
    old_width_ = width_; old_height_ = height_;
    down_x_ = pointer.x; down_y_ = pointer.y;
  }
  if (drag_) {
    const int dx = pointer.x - down_x_, dy = pointer.y - down_y_;
    if (drag_ == 1) { x_ = std::max(0, old_x_ + dx); y_ = old_y_ + dy; }
    else percent_ = gbrowser::cooldown::ResizePercent(old_scale_, old_width_, old_height_, dx, dy);
    Place();
  }
  return drag_ || inside;
}
}
