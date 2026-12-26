#pragma once
#include "../src/pane_geometry.h"
#include <stdexcept>
namespace gbrowser::checks {
inline void PaneGeometryContract() {
  const auto check=[](bool value){if(!value) throw std::runtime_error("pane geometry contract failed");};
  const auto anchored=panes::PrimaryAnchoredResize({700,80,640,700},594,594,{0,0,1440,900},640);
  check(anchored && anchored->x==106 && anchored->width==1234 && anchored->x+594==700);
  const auto closed=panes::PrimaryAnchoredResize(*anchored,-594,-594,{0,0,1440,900},640);
  check(closed && closed->x==700 && closed->width==640);
  const auto near_left=panes::PrimaryAnchoredResize({80,80,640,700},594,594,{0,0,1440,900},640);
  check(near_left && near_left->x==0 && near_left->width==1234 && near_left->height==700);
  check(!panes::PrimaryAnchoredResize({80,80,640,700},801,801,{0,0,1440,900},640));
  check(panes::PrimaryAnchoredResize({-800,80,640,700},594,594,{-1440,0,1440,900},640).has_value());
  for(int count:{1,2}) for(int budget:{0,100,300,900,2400}) for(int wanted:{0,100,500,1200}) for(int crop:{0,64,256}) {
    const int result=panes::FitGameWidth(wanted,budget,count,crop,160);
    const auto used=[=](int width){return width*count-std::clamp(crop,0,std::max(0,width-160));};
    check(result>=0 && result<=wanted && used(result)<=budget);
    check(result==wanted || result==budget || used(result+1)>budget);
  }
}
}
