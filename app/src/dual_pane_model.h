#pragma once
#include "pane_geometry.h"
#include <cstdint>

namespace gbrowser::panes {
// One synchronous geometry commit, with creation blocked until layout completes.
// No renderer, profile, timer or native window is owned by this state machine.
template<class Plan> class DualTransition {
 public:
  bool Begin(const Plan& plan) {
    if (active_ || committing_) return false;
    plan_ = plan; active_ = true; ++generation_; return true;
  }
  bool active() const { return active_; }
  uint64_t generation() const { return generation_; }
  const Plan& plan() const { return plan_; }
  bool CanCreate(bool dual) const { return dual && !active_ && !committing_; }
  template <class Apply> bool Commit(uint64_t generation, Apply apply) {
    if (!active_ || committing_ || generation != generation_) return false;
    committing_ = true;
    struct Reset {
      DualTransition& state;
      ~Reset() { state.active_ = false; state.committing_ = false; }
    } reset{*this};
    const bool applied = apply(plan_);
    return applied && active_ && generation == generation_;
  }
  void Cancel() { active_ = false; ++generation_; }
 private:
  Plan plan_{};
  uint64_t generation_ = 0;
  bool active_ = false, committing_ = false;
};

struct Split {
  Rect primary, secondary;
  int clipped;
};
inline int MenuCut(int width, int measured, int minimum = 160) {
  return std::clamp(measured, 0, std::max(0, width - minimum));
}
// The original secondary viewport is clipped by its parent, never stretched.
inline Split SplitGame(Rect area, int wanted, int crop) {
  const int gap = std::min(6, area.width);
  const int width = FitGameWidth(wanted ? wanted : area.width, area.width - gap, 2, crop, 160);
  const int cut = MenuCut(width, crop);
  return {{area.x + width - cut + gap, area.y, width, area.height},
          {area.x, area.y, width - cut, area.height}, cut};
}

inline bool SameBounds(Rect a, Rect b) {
  return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}
struct ResizePlan { Rect from, to; bool opening; };
class Anchor {
 public:
  std::optional<ResizePlan> Open(Rect outer, Rect work, int width, int crop) const {
    if (width <= 0 || width > outer.width) return {};
    const int delta = width - MenuCut(width, crop) + 6;
    auto next = PrimaryAnchoredResize(outer, delta, delta, work, 640);
    if (!next) return {};
    return ResizePlan{outer, *next, true};
  }
  void Save(ResizePlan plan, Rect work) { saved_ = plan; work_ = work; }
  void Invalidate() { saved_.reset(); }
  ResizePlan Close(Rect outer, Rect work, int left) const {
    if (saved_ && SameBounds(outer, saved_->to) && SameBounds(work, work_))
      return {outer, saved_->from, false};
    const int delta = -std::clamp(left + 6, 0, std::max(0, outer.width - 640));
    auto next = PrimaryAnchoredResize(outer, delta, delta, work, 640);
    return {outer, next.value_or(outer), false};
  }
 private:
  std::optional<ResizePlan> saved_;
  Rect work_{};
};
}  // namespace gbrowser::panes
