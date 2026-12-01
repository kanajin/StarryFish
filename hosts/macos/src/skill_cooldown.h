#pragma once
#include "skill_cooldown_model.h"
namespace starryfish::mac {
std::optional<gbrowser::cooldown::Snapshot> ParseCooldown(const std::string& body);
}
