#pragma once
#include "skill_cooldown_model.h"
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

namespace gbrowser::webview::cooldown {
using gbrowser::cooldown::kUnknown;
using gbrowser::cooldown::kMissing;
using gbrowser::cooldown::Snapshot;
using gbrowser::cooldown::State;
using gbrowser::cooldown::BattleResponse;
using gbrowser::cooldown::BattleRoute;

// Only the JSON reader is platform-specific. Position, owner, missing-slot
// and stale-response rules are shared with the other hosts.
class JsonNode {
  using Value = winrt::Windows::Data::Json::IJsonValue;
  using Type = winrt::Windows::Data::Json::JsonValueType;
 public:
  explicit JsonNode(Value value = nullptr) : value_(value) {}
  bool IsObject() const { return value_ && value_.ValueType() == Type::Object; }
  bool IsArray() const { return value_ && value_.ValueType() == Type::Array; }
  bool IsNumber() const { return value_ && value_.ValueType() == Type::Number; }
  bool IsString() const { return value_ && value_.ValueType() == Type::String; }
  double Number() const { return value_.GetNumber(); }
  std::string String() const { return winrt::to_string(value_.GetString()); }
  bool Has(const char* key) const { return IsObject() && value_.GetObject().HasKey(winrt::to_hstring(key)); }
  JsonNode Get(const char* key) const {
    if (!Has(key)) return JsonNode();
    return JsonNode(value_.GetObject().GetNamedValue(winrt::to_hstring(key)));
  }
  uint32_t Size() const {
    return IsObject() ? value_.GetObject().Size() : IsArray() ? value_.GetArray().Size() : 0;
  }
  JsonNode At(uint32_t position) const { return JsonNode(value_.GetArray().GetAt(position)); }
  template <class F> void Each(F visit) const {
    for (const auto& entry : value_.GetObject()) visit(JsonNode(entry.Value()));
  }
 private:
  Value value_;
};

inline std::optional<Snapshot> Parse(const std::string& body) {
  using namespace winrt::Windows::Data::Json;
  if (body.size() > 1024 * 1024) return std::nullopt;
  JsonObject root;
  if (!JsonObject::TryParse(winrt::to_hstring(body), root)) return std::nullopt;
  return gbrowser::cooldown::ParseValue(JsonNode(root.as<IJsonValue>()));
}
}
