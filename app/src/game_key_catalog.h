#pragma once
#include "game_shortcuts.h"
#include <iterator>

namespace gbrowser::characters {
// Indices are part of SFKEYS and of the read-only game probe. Never sort by label.
inline constexpr const char* kActionNames[]{"打开 1 号位角色", "打开 2 号位角色", "打开 3 号位角色", "打开 4 号位角色",
    "刷新当前游戏页", "战斗 Back", "Quick 召唤", "打开召唤石面板",
    "点击第 1 个技能", "点击第 2 个技能", "点击第 3 个技能", "点击第 4 个技能",
    "治疗药水（绿色）", "群体回复药水（蓝色）", "回复药（Elixir）",
    "打开回复道具", "攻击 / 取消攻击", "FC（含 OK 确认）", "奥义发动 / 温存", "打开战斗 Menu", "活动药水 1", "活动药水 2", "活动药水 3"};
static_assert(std::size(kActionNames) == kCount);
inline constexpr const char* kGroupNames[]{"通用操作", "角色选择", "角色技能", "回复道具"};
inline constexpr int BindingGroup(size_t i) {
  if (i < 4) return 1;
  if (i >= 8 && i < 12) return 2;
  if ((i >= 12 && i < 15) || i >= 20) return 3;
  return 0;
}
inline std::string BindingName(unsigned key) {
  if (!key) return "未绑定";
  switch (key) {
    case 8: return "Backspace";
    case 9: return "Tab";
    case 13: return "Return";
    case 27: return "Esc";
    case 32: return "Space";
    case 37: return "←";
    case 38: return "↑";
    case 39: return "→";
    case 40: return "↓";
    case 46: return "Delete";
    case 0xba: return ";";
    case 0xbb: return "=";
    case 0xbc: return ",";
    case 0xbd: return "-";
    case 0xbe: return ".";
    case 0xbf: return "/";
    case 0xdb: return "[";
    case 0xdc: return "\\";
    case 0xdd: return "]";
    case 0xde: return "'";
  }
  if (key == 0xc0) return "`";
  if (key >= 0x70 && key <= 0x87) return "F" + std::to_string(key - 0x6f);
  if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return std::string(1, static_cast<char>(key));
  return "键 " + std::to_string(key);
}
}  // namespace gbrowser::characters
