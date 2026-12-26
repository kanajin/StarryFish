#pragma once
#include <cstdint>

namespace starryfish::model {
// Model input v2 uses physical pixels. Only the primary game accepts input.
inline constexpr int Width = 1504, Height = 1980, Stride = Width * 4;
inline constexpr double Scale = 1.5;
inline constexpr int MaxHoldMs = 2000;
struct View {
  int width, height, crop, copy_width, copy_height, left, top;
  constexpr int CssWidth() const { return (width * 2 + 2) / 3; }
  constexpr int CssHeight() const { return (height * 2 + 2) / 3; }
};
inline constexpr View Game{949, 1981, 96, 853, 1978, 1, 2};
inline constexpr View Tarou{570, 1921, 0, 570, 1918, 863, 62};
inline bool GamePoint(int px, int py, double& x, double& y) {
  if (px < Game.left || py < Game.top || px >= Game.left + Game.copy_width ||
      py >= Game.top + Game.copy_height) return false;
  x = (px - Game.left + Game.crop) / Scale;
  y = (py - Game.top) / Scale;
  return true;
}

// A completed frame can authorize at most one input, on the same document.
class Observation {
 public:
  void Reset() { ticket_ = 0; }
  void Publish(uint64_t ticket, uint64_t epoch) { ticket_ = ticket; epoch_ = epoch; }
  bool Consume(uint64_t ticket, uint64_t epoch) {
    const bool ok = ticket && ticket == ticket_ && epoch == epoch_;
    Reset();
    return ok;
  }
 private:
  uint64_t ticket_ = 0, epoch_ = 0;
};
}  // namespace starryfish::model
