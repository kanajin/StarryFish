#pragma once
#include <algorithm>
#include <cstddef>
#include <stdexcept>

namespace gbrowser::icon_tabs {
constexpr size_t kMaximum = 16;
struct Rect { int x = 0, y = 0, width = 0, height = 0; };
inline int PreferredWidth(size_t count,int pill,int gap) {
  if(pill<=0 || pill>10000 || gap<0 || gap>10000) throw std::invalid_argument("Invalid tab metrics");
  const int n=static_cast<int>(std::min(count,kMaximum));
  return n ? n*pill+(n-1)*gap : 0;
}
// Both drawing and hit testing use this ordering. Selection never raises a
// covered tab above the tabs to its right.
class Layout {
 public:
  Layout(int width,int height,size_t count,int pill=32,int row=30,int gap=4)
      :count_(std::min(count,kMaximum)),width_(std::max(0,width)),height_(std::max(0,height)),
       pill_(std::min(width_,pill)),row_(std::min(height_,row)),
       occupied_(std::min(width_,PreferredWidth(count_,pill,gap))) {
    if(row<=0 || row>10000) throw std::invalid_argument("Invalid tab height");
  }
  Rect Item(size_t position) const {
    if(position>=count_) return {};
    const int x=count_>1?static_cast<int>(position*(occupied_-pill_)/(count_-1)):0;
    return {x,(height_-row_)/2,pill_,row_};
  }
  int Hit(int x,int y) const {
    for(size_t i=count_;i>0;--i) {
      const auto r=Item(i-1);
      if(r.width && r.height && x>=r.x && x<r.x+r.width && y>=r.y && y<r.y+r.height) return static_cast<int>(i-1);
    }
    return -1;
  }
 private:
  size_t count_;
  int width_,height_,pill_,row_,occupied_;
};
}
