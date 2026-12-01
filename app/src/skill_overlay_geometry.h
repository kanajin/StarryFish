#pragma once
#include <algorithm>
#include <cmath>
namespace gbrowser::cooldown {
constexpr int kStripWidth=500,kStripHeight=54;
inline int ResizePercent(int initial,double width,double height,double dx,double dy) {
  const double length=width*width+height*height;
  if(length<=0) return std::clamp(initial,50,200);
  return static_cast<int>(std::lround(std::clamp(initial*(1.0+(dx*width+dy*height)/length),50.0,200.0)));
}
inline unsigned FittedDpi(unsigned owner_dpi,int percent,int width,int height) {
  const int desired=static_cast<int>(std::lround(owner_dpi*std::clamp(percent,50,200)/100.0));
  return static_cast<unsigned>(std::max(1,std::min({desired,std::max(1,width)*96/kStripWidth,std::max(1,height)*96/kStripHeight})));
}
}
