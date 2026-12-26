#include "window_pointer.h"
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <cmath>
namespace starryfish::linux_host {
WindowPointer::WindowPointer() : display_(XOpenDisplay(nullptr)) {
  int event, error, major, minor;
  xtest_ = display_ && XTestQueryExtension(static_cast<Display*>(display_), &event, &error, &major, &minor);
}
namespace {
bool VisibleAt(Display* display, Window window, int root_x, int root_y) {
  // Follow the topmost child under the pixel, rejecting obscuring siblings
  // (including other application windows) before reaching the CEF client.
  const auto root = DefaultRootWindow(display);
  Window at = root;
  for (int depth = 0; depth < 12; ++depth) {
    Window child;
    int x, y;
    if (!XTranslateCoordinates(display, root, at, root_x, root_y, &x, &y, &child)) return false;
    if (at == window) return child == None;
    if (child == None) return false;
    at = child;
  }
  return false;
}
}
std::optional<NativeCursor> WindowPointer::Locate(unsigned long window) {
  if (!xtest_ || !window) return {};
  auto* display = static_cast<Display*>(display_);
  Window focus, root, child;
  int mode, x, y, root_x, root_y;
  unsigned mask;
  if (!XGetInputFocus(display, &focus, &mode) || focus != window ||
      !XQueryPointer(display, window, &root, &child, &root_x, &root_y, &x, &y, &mask) ||
      root != DefaultRootWindow(display) || !VisibleAt(display, window, root_x, root_y) ||
      (mask & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask | Button1Mask | Button2Mask |
               Button3Mask | Button4Mask | Button5Mask))) return {};
  return NativeCursor{root_x - x, root_y - y, x, y};
}
bool WindowPointer::Dispatch(unsigned long window, const NativeCursor& expected, int x, int y, bool click) {
  auto* display = static_cast<Display*>(display_);
  const auto sample = Locate(window);
  if (!sample || sample->x != expected.x || sample->y != expected.y ||
      sample->origin_x != expected.origin_x || sample->origin_y != expected.origin_y ||
      !VisibleAt(display, window, sample->origin_x + x, sample->origin_y + y)) return false;
  if (!click) {
    if (!XTestFakeMotionEvent(display, DefaultScreen(display), sample->origin_x + x,
                              sample->origin_y + y, CurrentTime)) return false;
  } else {
    if (x != sample->x || y != sample->y) return false;
    if (!XTestFakeButtonEvent(display, Button1, True, CurrentTime)) return false;
    if (!XTestFakeButtonEvent(display, Button1, False, CurrentTime)) {
      XTestFakeButtonEvent(display, Button1, False, CurrentTime);
      XFlush(display);
      return false;
    }
  }
  XFlush(display);
  return true;
}
WindowPointer::~WindowPointer() { if (display_) XCloseDisplay(static_cast<Display*>(display_)); }
std::optional<Pointer> WindowPointer::Read(unsigned long window, double scale) {
  if (!display_ || !window || scale <= 0) return {};
  Window root, child;
  int root_x, root_y, x, y;
  unsigned mask;
  if (!XQueryPointer(static_cast<Display*>(display_), window, &root, &child, &root_x, &root_y, &x, &y, &mask))
    return {};
  return Pointer{int(std::floor(x / scale)), int(std::floor(y / scale)),
                 bool(mask & Button1Mask), bool(mask & Button2Mask)};
}
}
