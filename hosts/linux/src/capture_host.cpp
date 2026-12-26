#include "capture_host.h"
#include "capture_frame_model.h"
#include "capture_protocol.h"
#include "capture_transport.h"
#include "skill_cooldown_model.h"

#include <nlohmann/json.hpp>
#include <csignal>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <unistd.h>

namespace starryfish {
namespace {
using Json = nlohmann::json;
Json Parse(const std::string& text) {
  // Reject excessive nesting before constructing a recursive JSON tree.
  return Json::parse(text, [](int depth, Json::parse_event_t, Json&) {
    if (depth > 96) throw std::runtime_error("json_depth_limit");
    return true;
  });
}
struct Traits {
  using Value = std::shared_ptr<Json>;
  static Value Object() { return std::make_shared<Json>(Json::object()); }
  static Value Array() { return std::make_shared<Json>(Json::array()); }
  static Value Number(double n) { return std::make_shared<Json>(n); }
  static Value Bool(bool b) { return std::make_shared<Json>(b); }
  static Value String(const std::string& text) { return std::make_shared<Json>(text); }
  static Value Parse(const std::string& text) { return std::make_shared<Json>(starryfish::Parse(text)); }
  static bool IsNumber(const Value& v) { return v && v->is_number(); }
  static bool IsString(const Value& v) { return v && v->is_string(); }
  static bool IsObject(const Value& v) { return v && v->is_object(); }
  static bool IsArray(const Value& v) { return v && v->is_array(); }
  static size_t Size(const Value& v) { return v->size(); }
  static double Double(const Value& v) { return v->get<double>(); }
  static std::string Text(const Value& v) { return v->get<std::string>(); }
  static Value At(const Value& v, size_t i) { return Value(v, &v->at(i)); }
  static Value Field(const Value& v, const char* key) {
    return v && v->contains(key) ? Value(v, &v->at(key)) : Value{};
  }
  static void Set(const Value& v, const std::string& key, const Value& item) { (*v)[key] = *item; }
  static void Append(const Value& v, const Value& item) { v->push_back(*item); }
  template<class F> static void EachObject(const Value& v, F fn) {
    if (!IsObject(v)) throw std::runtime_error("invalid_json_object");
    for (auto& [key, item] : v->items()) fn(key, Value(v, &item));
  }
  template<class F> static void EachArray(const Value& v, F fn) {
    for (auto& item : *v) fn(Value(v, &item));
  }
};

struct Node {
  Traits::Value value;
  bool IsObject() const { return Traits::IsObject(value); }
  bool IsArray() const { return Traits::IsArray(value); }
  bool IsString() const { return Traits::IsString(value); }
  bool IsNumber() const { return Traits::IsNumber(value); }
  double Number() const { return Traits::Double(value); }
  std::string String() const { return Traits::Text(value); }
  size_t Size() const { return Traits::Size(value); }
  bool Has(const char* key) const { return IsObject() && value->contains(key); }
  Node Get(const char* key) const { return {Traits::Field(value, key)}; }
  Node At(size_t i) const { return {Traits::At(value, i)}; }
  template<class F> void Each(F fn) const {
    Traits::EachObject(value, [&](const auto&, const auto& child) { fn(Node{child}); });
  }
};
}  // namespace

namespace cef {
std::optional<gbrowser::cooldown::Snapshot> ParseCooldown(const std::string& body) {
  if (body.size() > 1024 * 1024) return {};
  try { return gbrowser::cooldown::ParseValue(Node{Traits::Parse(body)}); }
  catch (const std::exception&) { return {}; }
}
}

namespace capture {
namespace model = gbrowser::capture;
std::string CaptureBody(const std::string& text, const std::string& mime, bool base64) {
  return model::RedactBody<Traits>(text, mime, base64)->dump();
}
std::string CaptureFrameFields(const std::string& text, bool plain) {
  return model::GbfCooldownExtraction<Traits>(text, plain)->dump();
}
std::string CaptureHeaders(const std::string& text, bool& redacted) {
  return model::RedactHeaders<Traits>(Traits::Parse(text), redacted)->dump();
}
std::string CaptureValue(const std::string& text, bool& redacted) {
  return model::RedactJson<Traits>(Traits::Parse(text), redacted)->dump();
}
model::InitiatorSources CaptureSources(const std::string& text) {
  model::InitiatorSources result;
  model::InspectSources<Traits>(Traits::Parse(text), result);
  return result;
}
std::string CaptureMetadata(const std::string& text) {
  auto input = Traits::Parse(text);
  Json output = Json::object();
  bool redacted = false;
  for (auto name : {"url", "documentURL"}) {
    if (input->contains(name) && input->at(name).is_string())
      output[name] = model::RedactUrl(input->at(name).get<std::string>(), redacted);
  }
  for (auto name : {"method", "mimeType", "protocol", "type", "frameId", "loaderId", "target_session", "cdp_request_id"})
    if (input->contains(name) && input->at(name).is_string()) output[name] = input->at(name);
  for (auto name : {"status", "timestamp", "wallTime", "encodedDataLength"})
    if (input->contains(name) && input->at(name).is_number()) output[name] = input->at(name);
  auto headers = Traits::Field(input, "headers");
  if (Traits::IsObject(headers)) output["headers"] = *model::RedactHeaders<Traits>(headers, redacted);
  output["redacted"] = redacted;
  return output.dump();
}

static Json Status(const model::Status& s) {
  return {{"capture_id", s.capture_id}, {"state", s.state}, {"mode", s.mode},
          {"retention_seconds", s.retention_seconds}, {"expired_records", s.expired_records},
          {"started_at_ms", s.started_at_ms}, {"deadline_ms", s.deadline_ms},
          {"buffer_bytes", s.buffer_bytes}, {"record_count", s.record_count},
          {"dropped_records", s.dropped_records}, {"truncated_records", s.truncated_records},
          {"filtered_requests", s.filtered_requests}, {"capacity_bytes", s.capacity_bytes},
          {"record_limit_bytes", s.record_limit_bytes}, {"next_cursor", s.next_cursor}};
}
CaptureSession::CaptureSession(size_t capacity, size_t limit) : model_(std::to_string(getpid()), capacity, limit) {}
std::string CaptureSession::Call(const std::string& method, const std::string& arguments) {
  if (arguments.size() > 65536) throw std::runtime_error("arguments_too_large");
  const auto args = model::ParseToolArguments<Traits>(method, Traits::Parse(arguments));
  if (method == "gbf_capture_start") {
    auto result = Status(model_.Start(args.duration_seconds));
    result["observer_state"] = "arming; wait for observer_ready records before triggering actions";
    return result.dump();
  }
  if (method == "gbf_capture_status") return Status(model_.Get(args.capture_id)).dump();
  if (method == "gbf_capture_stop") return Status(model_.Stop(args.capture_id)).dump();
  if (method == "gbf_capture_clear") return Status(model_.Clear(args.capture_id)).dump();
  const auto page = model_.Read(args.capture_id, args.cursor, args.limit);
  auto result = Status(page.status);
  auto& records = result["records"] = Json::array();
  for (const auto& record : page.records) records.push_back(Parse(record));
  result["next_cursor"] = page.next_cursor;
  result["has_more"] = page.has_more;
  result["cursor_gap"] = page.cursor_gap;
  return result.dump();
}
void CaptureSession::Add(const std::string& id, size_t view, const std::string& request,
                         const std::string& kind, const std::string& json) {
  model_.Add(id, [&](uint64_t serial, uint64_t observed, size_t limit) {
    Json metadata = {{"capture_id", id}, {"view_id", view}, {"request_id", request}, {"kind", kind},
                     {"record_id", serial}, {"observed_at_ms", observed}};
    auto record = Parse(json);
    record.update(metadata);
    auto encoded = record.dump();
    if (encoded.size() + 128 > limit) {
      metadata.update(Json{{"truncated", true}, {"body_unavailable", true}, {"reason", "record_limit"}});
      return model::EncodedRecord{metadata.dump(), true};
    }
    const bool truncated = encoded.find("\"truncated\":true") != std::string::npos;
    return model::EncodedRecord{std::move(encoded), truncated};
  });
}
std::string CaptureCommand(CaptureSession& session, const std::string& command) {
  try {
    if (command.size() > 65536) throw std::runtime_error("invalid_capture_request_size");
    const auto request = Parse(command);
    const auto args = request.value("arguments", Json::object());
    auto result = session.Call(request.at("method").get<std::string>(), args.dump());
    return Json{{"result", Parse(result)}}.dump();
  } catch (const std::runtime_error& error) {
    return Json{{"error", error.what()}}.dump();
  } catch (...) { return R"({"error":"invalid_capture_request"})"; }
}

int RunCaptureMcp(pid_t browser) {
  if (browser <= 0 || !geteuid()) return 2;
  signal(SIGPIPE, SIG_IGN);
  std::string line;
  char byte;
  while (std::cin.get(byte)) {
    if (byte != '\n') {
      if (line.size() >= 65536) return 2;
      line.push_back(byte);
      continue;
    }
    Json response = {{"jsonrpc", "2.0"}, {"id", nullptr}};
    try {
      const auto request = Parse(line);
      line.clear();
      if (!request.contains("id")) continue;
      response["id"] = request.at("id");
      const auto method = request.at("method").get<std::string>();
      const auto params = request.value("params", Json::object());
      if (!params.is_object()) throw std::runtime_error("invalid_parameters");
      auto result = Json::object();
      if (method == "initialize") {
        auto protocol = params.value("protocolVersion", "");
        if (protocol != "2024-11-05" && protocol != "2025-03-26") protocol = "2025-06-18";
        result["protocolVersion"] = protocol;
        result["capabilities"] = {{"tools", Json::object()}};
        result["serverInfo"] = {{"name", "starryfish-gbf-capture"}, {"version", "1"}};
        result["instructions"] = model::Instructions();
      } else if (method == "tools/list") {
        result["tools"] = Parse(model::ToolsJson());
      } else if (method == "tools/call") {
        const auto name = params.at("name").get<std::string>();
        if (!model::IsTool(name)) throw std::runtime_error("unknown_tool");
        Json message = {{"method", name}, {"arguments", params.value("arguments", Json::object())}};
        Json payload;
        try { payload = Parse(posix::CaptureRequest(browser, message.dump())); }
        catch (...) { payload = {{"error", "browser_capture_endpoint_unavailable"}}; }
        result["content"] = Json::array({Json{{"type", "text"}, {"text", payload.dump()}}});
        result["isError"] = payload.contains("error");
      } else if (method != "ping") throw std::runtime_error("unknown_method");
      response["result"] = std::move(result);
    } catch (...) {
      line.clear();
      response["error"] = {{"code", -32600}, {"message", "Invalid request or unsupported method"}};
    }
    std::cout << response.dump() << std::endl;
    if (!std::cout) return 3;
  }
  return std::cin.eof() ? 0 : 3;
}
}  // namespace capture
}  // namespace starryfish
