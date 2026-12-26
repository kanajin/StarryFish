#pragma once
#include "capture_json_model.h"
#include <charconv>
#include <cstdint>
#include <cmath>
#include <utility>
#include <vector>
namespace gbrowser::capture {
inline std::string NormalizeCooldownKey(std::string key) {
  key = Lower(std::move(key));
  key.erase(std::remove_if(key.begin(), key.end(), [](unsigned char ch) { return !std::isalnum(ch); }), key.end());
  return key;
}
inline bool CooldownContextKey(const std::string& key) {
  return key.find("skill") != std::string::npos || key.find("ability") != std::string::npos || key == "abilities";
}
inline std::string CooldownField(const std::string& normalized_key, bool skill_context) {
  if (normalized_key == "recast" || normalized_key == "skillrecast" || normalized_key == "abilityrecast" ||
      normalized_key == "recasttime" || normalized_key == "recastturn" || normalized_key == "recastturns" ||
      normalized_key == "skillrecasttime" || normalized_key == "abilityrecasttime") return "recast";
  if (normalized_key == "cooldown" || normalized_key == "skillcooldown" || normalized_key == "abilitycooldown" ||
      normalized_key == "cooldownturn" || normalized_key == "cooldownturns" || normalized_key == "skillcooldownturns" ||
      normalized_key == "abilitycooldownturns") return "cooldown";
  if (normalized_key == "skillcd") return "skill_cd";
  if (normalized_key == "abilitycd") return "ability_cd";
  if (skill_context && normalized_key == "cd") return "cd";
  if (skill_context && (normalized_key == "remaincd" || normalized_key == "remainingcd" ||
      normalized_key == "remainingcooldown" || normalized_key == "remaincooldown" ||
      normalized_key == "remainingturns" || normalized_key == "turnsremaining")) return "remaining_cd";
  return {};
}
template<class J> bool CooldownInteger(const typename J::Value& value, int& result) {
  int parsed = 0;
  if (J::IsNumber(value)) {
    const auto number = J::Double(value);
    if (!std::isfinite(number) || std::floor(number) != number || number < 0 || number > 99) return false;
    parsed = static_cast<int>(number);
  } else if (J::IsString(value)) {
    const auto text = J::Text(value);
    const auto conversion = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (text.empty() || conversion.ec != std::errc{} || conversion.ptr != text.data() + text.size() || parsed < 0 || parsed > 99) return false;
  } else return false;
  result = parsed;
  return true;
}
inline bool ParseCooldownInteger(const std::string& text, int& result) {
  if (text.empty()) return false;
  int parsed = 0;
  const auto conversion = std::from_chars(text.data(), text.data() + text.size(), parsed);
  if (conversion.ec != std::errc{} || conversion.ptr != text.data() + text.size() || parsed < 0 || parsed > 99) return false;
  result = parsed;
  return true;
}
template<class J> bool ParseGbfFrameJson(const std::string& bytes, typename J::Value& parsed, std::string& format) {
  auto parse = [&](const std::string& candidate) {
    try {
      auto value = J::Parse(candidate);
      if (!J::IsObject(value) && !J::IsArray(value)) return false;
      parsed = value;
      return true;
    } catch (...) { return false; }
  };
  if (parse(bytes)) { format = "json"; return true; }
  size_t start = 0;
  while (start < bytes.size() && std::isspace(static_cast<unsigned char>(bytes[start]))) ++start;
  const auto json_start = bytes.find_first_of("{[", start);
  if (json_start == std::string::npos || json_start == start || json_start - start > 3 || bytes[json_start] != '[') return false;
  for (size_t index = start; index < json_start; ++index) {
    const auto ch = static_cast<unsigned char>(bytes[index]);
    if (!std::isdigit(ch)) return false;
  }
  if (!parse(bytes.substr(json_start))) return false;
  format = "prefixed_json";
  return true;
}
template<class J> void AddCooldownField(typename J::Value& fields, const std::string& field,
    const std::vector<unsigned>& indices, const std::vector<unsigned>& location, int value, bool& limited) {
  if (J::Size(fields) >= 64) { limited = true; return; }
  auto entry=J::Object();J::Set(entry,"field",J::String(field));
  auto positions=J::Array();for(const auto index:indices) J::Append(positions,J::Number(static_cast<double>(index)));
  auto steps=J::Array();for(const auto index:location) J::Append(steps,J::Number(static_cast<double>(index)));
  J::Set(entry,"location",steps);J::Set(entry,"indices",positions);J::Set(entry,"value",J::Number(value));J::Append(fields,entry);
}
template<class J> void WalkCooldownFields(const typename J::Value& value, const std::string& key, bool skill_context,
    const std::string& inherited_field, std::vector<unsigned>& indices, std::vector<unsigned>& location,
    typename J::Value& fields, unsigned depth, size_t& visited, bool& limited) {
  if (depth > 32 || visited >= 4096 || J::Size(fields) >= 64) { limited = true; return; }
  ++visited;
  if (J::IsObject(value)) {
    unsigned ordinal = 0;
    J::EachObject(value,[&](const std::string& property,const auto& child) {
      if (visited >= 4096 || J::Size(fields) >= 64) { limited = true; return; }
      const auto position = ordinal++;
      const auto decoded_name = DecodeName(DecodeName(property));
      if (Sensitive(decoded_name)) { ++visited; return; }
      const auto name = NormalizeCooldownKey(decoded_name);
      const bool context = skill_context || CooldownContextKey(name);
      auto field = CooldownField(name, context);
      if (field.empty()) field = inherited_field;
      bool add_index = false;
      unsigned object_index = 0;
      if (!inherited_field.empty()) {
        const auto conversion = std::from_chars(name.data(), name.data() + name.size(), object_index);
        add_index = !name.empty() && conversion.ec == std::errc{} && conversion.ptr == name.data() + name.size() && object_index < 1000;
        if (!add_index && name != "value" && name != "turn" && name != "cd" && name != "recast" && name != "cooldown" && name != "remaining")
          field.clear();
      }
      const bool pushed_index = add_index && indices.size() < 32;
      if (pushed_index) indices.push_back(object_index);
      location.push_back(position);
      WalkCooldownFields<J>(child, name, context, field, indices, location, fields, depth + 1, visited, limited);
      location.pop_back();
      if (pushed_index) indices.pop_back();
    });
    return;
  }
  if (J::IsArray(value)) {
    const auto array = value;
    for (uint32_t index = 0; index < J::Size(array); ++index) {
      if (visited >= 4096 || J::Size(fields) >= 64) { limited = true; return; }
      const bool pushed_index = indices.size() < 32;
      if (pushed_index) indices.push_back(index);
      location.push_back(index);
      WalkCooldownFields<J>(J::At(array,index), key, skill_context, inherited_field, indices, location, fields, depth + 1, visited, limited);
      location.pop_back();
      if (pushed_index) indices.pop_back();
    }
    return;
  }
  const auto field = inherited_field.empty() ? CooldownField(NormalizeCooldownKey(key), skill_context) : inherited_field;
  int number = 0;
  if (!field.empty() && CooldownInteger<J>(value, number)) AddCooldownField<J>(fields, field, indices, location, number, limited);
}
template<class J> typename J::Value GbfCooldownExtraction(const std::string& bytes, bool text_frame = true) {
  auto result=J::Object();J::Set(result,"parser",J::String("gbf_skill_cd_v1"));J::Set(result,"scope",J::String("cd_fields_only"));
  J::Set(result,"semantics",J::String("unverified_candidates"));
  auto fields=J::Array(); bool limited = false; std::string format = "unknown";
  if (!text_frame) J::Set(result,"state",J::String("binary_skipped"));
  else if (bytes.size() > 1024 * 1024) J::Set(result,"state",J::String("body_limit"));
  else {
    typename J::Value parsed{};
    if (ParseGbfFrameJson<J>(bytes, parsed, format)) {
      std::vector<unsigned> indices, location; size_t visited = 0;
      WalkCooldownFields<J>(parsed, "", false, "", indices, location, fields, 0, visited, limited);
    } else if (bytes.find('=') != std::string::npos) {
      format = "form";
      size_t begin = 0; unsigned ordinal = 0;
      while (begin <= bytes.size()) {
        if (ordinal >= 4096 || J::Size(fields) >= 64) { limited = true; break; }
        const auto end = bytes.find_first_of("&;", begin);
        const auto pair = bytes.substr(begin, end == std::string::npos ? end : end - begin);
        const auto equals = pair.find('=');
        if (equals != std::string::npos) {
          const auto decoded_key = DecodeName(DecodeName(pair.substr(0, equals)));
          const auto key = NormalizeCooldownKey(decoded_key);
          const auto field = Sensitive(decoded_key) ? "" : CooldownField(key, CooldownContextKey(key));
          int number = 0;
          if (!field.empty() && ParseCooldownInteger(DecodeName(pair.substr(equals + 1)), number))
            AddCooldownField<J>(fields, field, {}, {ordinal}, number, limited);
        }
        ++ordinal;
        if (end == std::string::npos) break;
        begin = end + 1;
      }
    }
    if (J::Size(fields)) J::Set(result,"state",J::String("matched"));
    else if (format == "json" || format == "prefixed_json" || format == "form") J::Set(result,"state",J::String("no_cd_fields"));
    else J::Set(result,"state",J::String("unrecognized_frame"));
  }
  J::Set(result,"format",J::String(format)); J::Set(result,"field_count",J::Number(static_cast<double>(J::Size(fields))));
  if (limited) J::Set(result,"truncated",J::Bool(true));
  J::Set(result,"fields",fields);
  return result;
}
}
