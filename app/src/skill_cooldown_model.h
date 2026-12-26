#pragma once
#include "gbf_policy.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

namespace gbrowser::cooldown {
constexpr int kUnknown = -2, kMissing = -1;
struct Snapshot {
  std::array<std::array<int, 4>, 4> cells{};
  Snapshot() { for (auto& row : cells) row.fill(kUnknown); }
};
// The host supplies a read-only JSON node; no browser or OS type escapes here.
template <class Node> std::optional<int> Integer(const Node& value) {
  if (value.IsNumber()) {
    const auto number = value.Number();
    if (std::isfinite(number) && number >= 0 && number <= 999999 && std::floor(number) == number)
      return static_cast<int>(number);
  } else if (value.IsString()) {
    const auto text = value.String();
    if (!text.empty() && text.size() <= 6 && text.find_first_not_of("0123456789") == text.npos)
      return std::stoi(text);
  }
  return std::nullopt;
}
inline bool BattleResponse(const std::string& url) {
  if (!IsGbfPageUrl(url) || IsGbfLoginUrl(url)) return false;
  const auto origin = url.find('/', url.find("://") + 3);
  if (origin == std::string::npos) return false;
  const auto path = url.substr(origin, url.find_first_of("?#", origin) - origin);
  return (path.rfind("/rest/raid/", 0) == 0 || path.rfind("/rest/multiraid/", 0) == 0) &&
      path.size() >= 5 && path.compare(path.size() - 5, 5, ".json") == 0;
}
inline std::string BattleRoute(const std::string& url) {
  if (!IsGbfPageUrl(url) || IsGbfLoginUrl(url)) return {};
  const auto hash = url.find('#');
  if (hash == std::string::npos) return {};
  const auto route = url.substr(hash + 1, 256);
  return route.rfind("raid/", 0) == 0 || route.rfind("raid_multi/", 0) == 0 ? route : std::string{};
}
template <class Node> std::optional<Snapshot> ParseValue(Node root) {
  if (!root.IsObject()) return std::nullopt;
  auto container = root;
  const auto status = root.Get("status");
  if (status.IsObject() && status.Has("ability")) container = status;
  if (!container.Has("ability")) return std::nullopt;
  Snapshot result;
  const auto ability = container.Get("ability");
  if (!ability.IsObject()) return result;
  std::array<bool, 4> occupied{};
  ability.Each([&](const Node& character) {
    if (!character.IsObject()) return;
    const auto position = Integer(character.Get("pos"));
    if (!position || *position >= 4) return;
    auto& row = result.cells[static_cast<size_t>(*position)];
    if (occupied[static_cast<size_t>(*position)]) { row.fill(kUnknown); return; }
    occupied[static_cast<size_t>(*position)] = true;
    const auto list = character.Get("list");
    if (!list.IsObject() || !list.Size()) return;
    for (size_t skill = 0; skill < row.size(); ++skill) {
      const auto key = std::to_string(skill + 1);
      if (!list.Has(key.c_str())) { row[skill] = kMissing; continue; }
      const auto value = list.Get(key.c_str());
      if (!value.IsArray() || !value.Size()) continue;
      const auto metadata = value.At(0);
      if (!metadata.IsObject()) continue;
      if (metadata.Has("ability-character-num")) {
        const auto owner = Integer(metadata.Get("ability-character-num"));
        if (!owner || *owner != *position) continue;
      }
      const auto remaining = Integer(metadata.Get("ability-recast"));
      if (remaining) row[skill] = *remaining;
    }
  });
  return result;
}
class State {
 public:
  void Reset() { ++epoch_; sequence_ = 0; snapshot_ = Snapshot{}; }
  uint64_t epoch() const { return epoch_; }
  const Snapshot& snapshot() const { return snapshot_; }
  bool Apply(uint64_t epoch, uint64_t sequence, const Snapshot& snapshot) {
    if (epoch != epoch_ || sequence < sequence_) return false;
    sequence_ = sequence; snapshot_ = snapshot; return true;
  }
 private:
  uint64_t epoch_ = 0, sequence_ = 0;
  Snapshot snapshot_;
};
}
