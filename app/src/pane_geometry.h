#pragma once
#include <algorithm>
#include <optional>
namespace gbrowser::panes {
struct Rect { int x=0,y=0,width=0,height=0; };
// Keep the primary pane anchored as far as the display's work area permits.
inline std::optional<Rect> PrimaryAnchoredResize(Rect old,int delta,int primary_delta,Rect work,int minimum) {
  const int width=std::max(minimum,old.width+delta);
  if(width>work.width) return {};
  const int left=std::clamp(old.x-primary_delta,work.x,work.x+work.width-width);
  return Rect{left,old.y,width,old.height};
}
inline int FitGameWidth(int wanted,int budget,int count,int crop,int minimum_uncropped) {
  int low=0,high=std::min(wanted,budget);
  while(low<high) {
    const int mid=low+(high-low+1)/2;
    const int cut=std::clamp(crop,0,std::max(0,mid-minimum_uncropped));
    if(mid*count-cut<=budget) low=mid;else high=mid-1;
  }
  return low;
}
}
