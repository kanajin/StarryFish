#pragma once
#include "convenience_layout.h"
#include "dual_pane_model.h"

namespace gbrowser::webview {
struct DualResizePlan {
  RECT from{}, to{};
  PaneLayout before{}, after{};
  bool opening = false;
};

using DualTransition = gbrowser::panes::DualTransition<DualResizePlan>;
}
