#pragma once
#include "../src/skill_overlay_geometry.h"
#include <stdexcept>
namespace gbrowser::checks {
inline void SkillOverlayContract() {
  const auto check=[](bool condition){if(!condition) throw std::runtime_error("skill overlay geometry mismatch");};
  using namespace gbrowser::cooldown;
  check(ResizePercent(100,500,54,500,54)==200);
  check(ResizePercent(100,500,54,-500,-54)==50);
  check(ResizePercent(100,500,54,0,0)==100);
  check(ResizePercent(250,0,0,10,10)==200);
  check(FittedDpi(96,100,1000,300)==96);
  check(FittedDpi(144,200,1500,162)==288);
  for(unsigned dpi:{96U,144U,192U}) for(int percent:{50,100,150,200})
    for(int width:{50,250,500,1000,2000}) for(int height:{10,30,54,200}) {
      const auto fitted=FittedDpi(dpi,percent,width,height);
      check(std::lround(kStripWidth*fitted/96.0)<=width);
      check(std::lround(kStripHeight*fitted/96.0)<=height);
      check(fitted<=static_cast<unsigned>(std::lround(dpi*percent/100.0)));
    }
}
}
