#pragma once
#include "../src/helper_target_model.h"
#include <stdexcept>
#include <utility>
namespace gbrowser::checks {
inline void HelperTargetContract() {
  const auto Require=[](bool value,const char* message){if(!value)throw std::runtime_error(message);};
  const auto result = gbrowser::helper::ParseTargetReply("\"7:2147483647:0:2147483647\"", 7);
  Require(result.id == 2147483647 && result.reason == 0, "full positive tab ID rejected");
  Require(gbrowser::helper::ParseTargetReply("\"7:0:4:-1\"", 7).sample == -1,
      "numeric rejection diagnostics lost");
  for (const auto* value : {"null", "\"6:1:0:1\"", "\"7:2147483648:0:2147483648\"",
       "\"7:-1:0:-1\"", "\"7:0:0:0\"", "\"7:1:3:0\"", "\"7:0:5:0\"",
       "\"7:1:0:2\"", "\"7:0:3:1\"", "\"7:1:0:1:0\"", "\"7:1:0\"", "\"7:1:0:1\\n\""}) {
    bool rejected = false;
    try { gbrowser::helper::ParseTargetReply(value, 7); } catch (const std::exception&) { rejected = true; }
    Require(rejected, "invalid/stale target reply accepted");
  }

  Require(!helper::NeedsHelperTargetNavigation(7,7,true),"bound helper was reloaded");
  Require(helper::NeedsHelperTargetNavigation(0,7,false),"new helper was not loaded");
  for (const auto& pair : {std::pair{7,8}, std::pair{0,0}, std::pair{0,7}}) {
    bool rejected=false;try{helper::NeedsHelperTargetNavigation(pair.first,pair.second,true);}catch(...){rejected=true;}
    Require(rejected,"changed/unbound target was accepted");
  }
}
}
