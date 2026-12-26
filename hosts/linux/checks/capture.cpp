#include "capture_host.h"
#include "capture_transport.h"
#include "proxy_options.h"
#include "platform_paths.h"
#include "embedded_scripts.h"
#include "skill_cooldown_model.h"
#include <nlohmann/json.hpp>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace starryfish::cef {
std::optional<gbrowser::cooldown::Snapshot> ParseCooldown(const std::string&);
}
namespace {
void Check(bool value) { if (!value) throw std::runtime_error("Offline Linux model check failed"); }
}
int main() {
  using namespace starryfish;
  using Json = nlohmann::json;
  char path[] = "/tmp/starryfish-model-XXXXXX";
  Check(geteuid() && mkdtemp(path) && setenv("XDG_RUNTIME_DIR", path, 1) == 0);
  {
    using namespace linux_host;
    std::optional<ProxyOption> observed;
    int writes = 0;
    auto apply = [&](const auto& v) { ++writes; observed = v; return true; };
    auto matches = [&](const auto& v) { return observed == v; };
    ProxyOptions proxy(path, kProxyPresets);
    Check(proxy.Restore(apply, matches) && writes == 0 && proxy.items().size() == 4);
    Check(proxy.Select(1, apply, matches) && writes == 1 && proxy.Current(matches) == 1);
    Check(!proxy.Select(0, [](const auto&) { return true; }, matches) && proxy.uncertain());
    ProxyOptions recovery(path, kProxyPresets);
    Check(!recovery.Restore(apply, matches) && !recovery.Select(1000, apply, matches) && writes == 1);
    Check(recovery.Select(0, apply, matches) && writes == 2 && recovery.Current(matches) == 0);
    Check(recovery.Select(0, apply, matches) && writes == 2);
    const std::string config = R"({"+local":{"name":"local","profileType":"FixedProfile","fallbackProxy":{"scheme":"socks5","host":"127.0.0.1","port":9999}}})";
    for (const std::string invalid : {"{}", R"({"+x":{"name":"x","profileType":"SwitchProfile"}})",
      R"({"+x":{"name":"x","profileType":"PacProfile","pacUrl":"http://127.0.0.1:80@outside.invalid/test"}})",
      R"({"+x":{"name":"x","profileType":"FixedProfile","fallbackProxy":{"scheme":"http","host":"a@b","port":88}}})",
      R"({"+x":{"name":"x","name":"x","profileType":"PacProfile","pacUrl":"http://127.0.0.1:88/test"}})"}) {
      bool rejected = false;
      try { ImportOptions(invalid); } catch (...) { rejected = true; }
      Check(rejected);
    }
    AtomicWrite(path, "zeroomega-options.json", config);
    Check(recovery.Import() && recovery.Select(4, apply, matches) && writes == 3);
    Check(observed->endpoint == "socks5://127.0.0.1:9999");
    observed.reset();
    ProxyOptions saved(path, kProxyPresets);
    Check(saved.Restore(apply, matches) && writes == 4 && saved.Current(matches) == 4);
    AtomicWrite(path, "zeroomega-options.json", std::string(config).replace(config.find("9999"), 4, "8000"));
    ProxyOptions changed(path, kProxyPresets);
    Check(!changed.Restore(apply, matches) && writes == 4);
    Check(unlink((std::string(path) + "/zeroomega-options.json").c_str()) == 0);
    Check(unlink((std::string(path) + "/native-proxy.state").c_str()) == 0);
  }
  capture::CaptureSession session;
  auto call = [](const char* name, Json args) {
    const auto request = Json{{"method", name}, {"arguments", args}}.dump();
    return Json::parse(posix::CaptureRequest(getpid(), request));
  };
  {
    posix::CaptureServer server([&](const std::string& text) { return capture::CaptureCommand(session, text); });
    Check(call("gbf_capture_start", {{"mode", "rolling"}, {"duration_seconds", 2}}).contains("error"));
    const auto started = call("gbf_capture_start", {{"mode", "rolling"}}).at("result");
    Check(started.at("retention_seconds") == 600);
    auto id = started.at("capture_id").get<std::string>();
    auto record = capture::CaptureMetadata(R"({"url":"https://example.invalid/?token=fixture","headers":{"Authorization":"fixture"},"method":"GET"})");
    Check(record.find("fixture") == record.npos);
    Check(capture::CaptureBody(R"({"password":"fixture"})", "application/json").find("fixture") == std::string::npos);
    Check(Json::parse(capture::CaptureBody("opaque", "text/plain")).at("body_unavailable") == true);
    session.Add(id, 1, "request", "response", record);
    Check(call("gbf_capture_read", {{"capture_id", id}, {"limit", 1}}).at("result").at("records").size() == 1);
    Check(call("gbf_capture_stop", {{"capture_id", id}}).contains("result"));
    Check(call("gbf_capture_clear", {{"capture_id", id}}).contains("result"));
    Check(call("gbf_capture_start", {{"duration_seconds", 601}}).contains("error"));
    Check(call("unknown", Json::object()).contains("error"));
    Check(call("gbf_capture_start", Json::object()).at("result").at("mode") == "bounded");
    Check(call("gbf_capture_read", {{"capture_id", id}}).contains("error"));
    const auto snapshot = cef::ParseCooldown(R"({"ability":{"a":{"pos":0,"list":{"1":[{"ability-recast":2}]}}}})");
    Check(snapshot && snapshot->cells[0][0] == 2 && snapshot->cells[0][1] == gbrowser::cooldown::kMissing);
    Check(!cef::ParseCooldown("{") && !cef::ParseCooldown(std::string(1024 * 1024 + 1, 'x')));
  }
  Check(rmdir((std::string(path) + "/StarryFish").c_str()) == 0 && rmdir(path) == 0);
  std::cout << "PASS synthetic proxy choice and recovery, XDG socket, capture session, redaction, cooldown\n";
}
