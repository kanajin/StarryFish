#pragma once
#include "../src/helper_window_model.h"
#include <stdexcept>
namespace gbrowser::checks {
inline void HelperWindowContract(){
  using namespace helper;
  const auto check=[](bool ok){if(!ok)throw std::runtime_error("helper window contract failed");};
  const std::string origin="chrome-extension://"+std::string(32,'a');
  check(kWindowLimit==4 && WindowEntries(WindowRole::Tarou).size()==12);
  for(const auto& entry:WindowEntries(WindowRole::Tarou)){
    check(WindowEntry(WindowRole::Tarou,origin,origin+'/'+entry)==entry);
    check(!WindowEntry(WindowRole::Arcarum,origin,origin+'/'+entry));
    for(const auto& suffix:{"#hash","&extra=1","/","%00"})check(!WindowEntry(WindowRole::Tarou,origin,origin+'/'+entry+suffix));
  }
  const auto panel=origin+"/src/panel/index.html";
  check(WindowEntry(WindowRole::Arcarum,origin,panel).has_value());
  check(!WindowEntry(WindowRole::Tarou,origin,panel));
  for(const auto* name:{"Debug","WindowPanel","ExportRecord?x","exportrecord"})
    check(!WindowEntry(WindowRole::Tarou,origin,origin+"/src/views/popup/main.html?"+name));
  check(!WindowEntry(WindowRole::Tarou,"https://invalid.test",origin+"/src/views/popup/main.html?ExportRecord"));
  check(WindowPage(panel,panel+"#section") && !WindowPage(panel,panel+"?extra") && !WindowPage(panel,panel+"#bad\\value"));
}
}
