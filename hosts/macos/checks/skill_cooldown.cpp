#include "skill_cooldown.h"
#include "../../../app/checks/skill_cooldown_contract.h"
#include <iostream>
#include <stdexcept>
int main() {
  gbrowser::cooldown::RunContract(starryfish::mac::ParseCooldown, [](bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
  });
  std::cout << "PASS shared skill CD contract with Foundation JSON\n";
}
