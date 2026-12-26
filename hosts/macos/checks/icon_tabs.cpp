#include "icon_tab_model.h"
#include "game_navigation.h"
#include "../../../app/checks/pane_geometry_contract.h"
#include "../../../app/checks/skill_overlay_contract.h"
#include <stdexcept>
#include <iostream>
using namespace gbrowser::icon_tabs;
void Require(bool value) { if(!value) throw std::runtime_error("icon tab geometry mismatch"); }
int main() {
  gbrowser::checks::PaneGeometryContract();
  gbrowser::checks::SkillOverlayContract();
  for(unsigned dpi:{96U,144U,192U}) for(int room:{0,1,16,32,43,64,120,284,400,1000})
    for(size_t count:{size_t{0},size_t{1},size_t{8},size_t{16},size_t{17}}) {
      const auto px=[dpi](int value){return (value*static_cast<int>(dpi)+48)/96;};
      const Layout tabs(px(room),px(34),count,px(32),px(30),px(4));
      int previous=-1;
      for(size_t i=0;i<std::min(count,kMaximum);++i) {
        const auto r=tabs.Item(i); Require(r.x>=previous && r.x+r.width<=px(room)); previous=r.x;
      }
      for(int x=0;x<px(room);++x) {
        const int hit=tabs.Hit(x,px(17)); if(hit<0) continue;
        const auto r=tabs.Item(static_cast<size_t>(hit)); Require(x>=r.x && x<r.x+r.width);
        for(size_t i=static_cast<size_t>(hit)+1;i<std::min(count,kMaximum);++i) {
          const auto right=tabs.Item(i); Require(x<right.x || x>=right.x+right.width);
        }
      }
      Require(tabs.Hit(-1,0)==-1 && tabs.Hit(px(room),px(17))==-1);
    }
  const Layout squeezed(43,34,8);
  Require(squeezed.Item(7).x==11 && squeezed.Item(0).width==32 && squeezed.Hit(11,17)==7);
  const Layout normal(1000,34,8);
  Require(normal.Item(7).x==252 && normal.Hit(33,17)==-1);
  for(const char* route:{"https://game.granbluefantasy.jp/#raid_multi/1","https://gbf.game.mbga.jp/#quest/supporter_raid/1/2"}) {
    Require(gbrowser::CopyableGameRoute<char>(route));
    Require(gbrowser::PlanGameCopy<char>(route,route)==gbrowser::GameCopy::Reload);
    Require(gbrowser::PlanGameCopy<char>(route,"about:blank")==gbrowser::GameCopy::Navigate);
  }
  for(const char* route:{"https://game.granbluefantasy.jp/","https://connect.mobage.jp/#raid_multi/1",
      "http://game.granbluefantasy.jp/#raid_multi/1","https://game.granbluefantasy.jp.evil.test/#raid_multi/1",
      "https://game.granbluefantasy.jp/login#raid_multi/1","about:blank","chrome-extension://id/#raid_multi/1"}) {
    Require(!gbrowser::CopyableGameRoute<char>(route));
    Require(gbrowser::PlanGameCopy<char>(route,route)==gbrowser::GameCopy::None);
  }
  std::cout<<"PASS icon overlap, rightmost hits, DPI, narrow/empty strips and tab limits\n";
}
