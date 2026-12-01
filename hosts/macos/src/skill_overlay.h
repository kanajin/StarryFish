#pragma once
#include "skill_cooldown.h"
#include "pane_geometry.h"
#include <functional>
#include <memory>
namespace starryfish::mac {
class CooldownOverlay {
 public:
  explicit CooldownOverlay(std::function<void()> close);
  ~CooldownOverlay();
  void Update(const gbrowser::cooldown::Snapshot&,bool secondary,bool dark);
  void Align(void* parent,gbrowser::panes::Rect area,bool visible);
  bool Owns(void* window) const;
  bool visible() const;
  int percent() const;
  gbrowser::panes::Rect bounds() const;
  void MoveTo(double x,double y);
  void Resize(int initial,double width,double height,double dx,double dy);
  void SetPercent(int percent);
  bool secondary() const;
  const gbrowser::cooldown::Snapshot& snapshot() const;
#ifdef STARRYFISH_SHELL_SMOKE
  std::string RenderFixture() const;
#endif
 private:
  struct State;
  std::unique_ptr<State> state_;
};
}
