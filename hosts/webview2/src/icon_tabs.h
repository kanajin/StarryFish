#pragma once
#include "ui_interaction.h"
#include "icon_tab_model.h"

namespace gbrowser::webview {
inline int IconTabsPreferredWidth(size_t count, unsigned dpi) {
  return icon_tabs::PreferredWidth(count, UiPixels(32, dpi), UiPixels(4, dpi));
}
class IconTabLayout {
 public:
  IconTabLayout(int width, int height, unsigned dpi, size_t count)
      : layout_(width, height, count, UiPixels(32, dpi), UiPixels(30, dpi), UiPixels(4, dpi)) {}
  Rect Item(size_t position) const {
    const auto r = layout_.Item(position);
    return {r.x, r.y, r.width, r.height};
  }
  int Hit(int x, int y) const { return layout_.Hit(x, y); }
 private:
  icon_tabs::Layout layout_;
};
}
