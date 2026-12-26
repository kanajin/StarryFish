#pragma once
#include <optional>

namespace starryfish::linux_host {
// A dedicated XWayland connection. Native motion requires the exact focused
// client window and a fresh unobstructed hit test. Never grab the pointer.
struct NativeCursor { int origin_x, origin_y, x, y; };
struct Pointer { int x, y; bool left, middle; };
class WindowPointer {
 public:
  WindowPointer();
  ~WindowPointer();
  WindowPointer(const WindowPointer&) = delete;
  WindowPointer& operator=(const WindowPointer&) = delete;
  std::optional<Pointer> Read(unsigned long window, double scale);
  std::optional<NativeCursor> Locate(unsigned long window);
  bool Dispatch(unsigned long window, const NativeCursor& expected, int x, int y, bool click);
  bool available() const { return xtest_; }
 private:
  bool xtest_ = false;
  void* display_;
};
}
