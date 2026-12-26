#include "proxy_options.h"
#include "platform_paths.h"
#include "proxy_preference_model.h"
#include "proxy_profile_model.h"
#include <algorithm>
#include <charconv>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>

namespace starryfish::linux_host {
namespace {
using Json = nlohmann::json;
constexpr auto kFile = "native-proxy.state";
constexpr auto kImport = "zeroomega-options.json";
constexpr size_t kLimit = 64;
void Require(bool valid) { if (!valid) throw std::invalid_argument("Invalid proxy option"); }
void Fields(const Json& obj, const std::set<std::string>& supported) {
  Require(obj.is_object());
  for (const auto& [key, value] : obj.items()) Require(supported.count(key));
}
bool Host(std::string_view host) {
  if (host.empty() || host.size() > 253 ||
      host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.") != host.npos)
    return false;
  for (;;) {
    auto i = host.find('.');
    auto label = host.substr(0, i);
    if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
    if (i == host.npos) return true;
    host.remove_prefix(i + 1);
  }
}
bool LocalPac(std::string_view url) {
  if (url.size() > 1024 || !url.starts_with("http://127.0.0.1:")) return false;
  url.remove_prefix(sizeof("http://127.0.0.1:") - 1);
  const auto slash = url.find('/');
  if (slash == url.npos || !slash || slash > 5 || url.front() == '0') return false;
  unsigned int port = 0;
  const auto parsed = std::from_chars(url.data(), url.data() + slash, port);
  return parsed.ec == std::errc{} && parsed.ptr == url.data() + slash && port > 0 && port <= 65535 &&
         url.substr(slash).find_first_not_of("/abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == url.npos;
}
ProxyOption Parse(const std::string& name, const Json& value) {
  Require(gbrowser::ValidProxyProfileName(name) && value.at("name") == name &&
          name.find_first_of("&\t") == name.npos && name != "direct" && name != "system");
  const auto& kind = value.at("profileType");
  if (kind == "PacProfile") {
    Fields(value, {"name", "profileType", "pacUrl", "color", "revision"});
    const std::string url = value.at("pacUrl");
    Require(LocalPac(url));
    return {name, "pac_script", url, ""};
  }
  Require(kind == "FixedProfile");
  Fields(value, {"name", "profileType", "fallbackProxy", "bypassList", "color", "revision"});
  const auto& proxy = value.at("fallbackProxy");
  Fields(proxy, {"scheme", "host", "port"});
  const std::string scheme = proxy.at("scheme"), host = proxy.at("host");
  const auto& port = proxy.at("port");
  Require(Host(host) && port.is_number_integer() && port > 0 && port <= 65535 &&
          (scheme == "http" || scheme == "https" || scheme == "socks4" || scheme == "socks5"));
  std::string bypass;
  if (value.contains("bypassList")) {
    const auto& list = value.at("bypassList");
    Require(list.is_array() && list.size() <= 64);
    for (const auto& item : list) {
      Fields(item, {"conditionType", "pattern"});
      const std::string pattern = item.at("pattern");
      Require(item.at("conditionType") == "BypassCondition" &&
              (pattern == "::1" || Host(pattern) || (pattern.starts_with("*.") && Host(pattern.substr(2)))));
      if (!bypass.empty()) bypass += ";";
      bypass += pattern == "::1" ? "[::1]" : pattern;
    }
  }
  return {name, "fixed_servers", scheme + "://" + host + ":" + port.dump(), bypass};
}
std::string Record(const ProxyOption& option, bool pending) {
  const auto choice = gbrowser::EncodeProxyPreference({gbrowser::ProxyAction::Custom, pending, option.name});
  // A renamed/edited profile is never automatically applied at startup.
  return choice + Json::array({option.mode, option.endpoint, option.bypass}).dump() + "\n";
}
}  // namespace

std::vector<ProxyOption> ImportOptions(const std::string& bytes) {
  Require(!bytes.empty() && bytes.size() <= 1024 * 1024);
  std::vector<std::set<std::string>> keys;
  const auto tree = Json::parse(bytes, [&](int depth, Json::parse_event_t kind, Json& item) {
    Require(depth <= 16);
    if (kind == Json::parse_event_t::object_start) keys.emplace_back();
    if (kind == Json::parse_event_t::key) Require(!keys.empty() && keys.back().insert(item.get<std::string>()).second);
    if (kind == Json::parse_event_t::object_end) keys.pop_back();
    return true;
  });
  Require(tree.is_object());
  std::vector<ProxyOption> options;
  for (const auto& [key, value] : tree.items()) {
    if (!key.starts_with('+')) continue;  // Ignore extension metadata.
    Require(options.size() < kLimit);
    options.push_back(Parse(key.substr(1), value));
  }
  Require(!options.empty());
  return options;
}
ProxyOptions::ProxyOptions(const std::filesystem::path& config, const std::string& presets)
    : config_(config), options_{{"system", "system", "", ""}, {"direct", "direct", "", ""}} {
  auto builtin = ImportOptions(presets);
  Require(builtin.size() == 2);
  options_.insert(options_.end(), builtin.begin(), builtin.end());
}
bool ProxyOptions::Import() {
  try {
    const auto data = ReadPrivateFile(config_, kImport, 1024 * 1024);
    if (!data || busy_) return false;
    auto items = ImportOptions(*data);
    std::vector<ProxyOption> next(options_.begin(), options_.begin() + 4);
    for (auto& item : items) {
      if (std::any_of(next.begin(), next.end(), [&](const auto& v) { return item.name == v.name; })) return false;
      next.push_back(std::move(item));
    }
    options_.swap(next);
    return true;
  } catch (...) { return false; }
}
bool ProxyOptions::Restore(const Operation& write, const Operation& matches) {
  try {
    const auto saved = ReadPrivateFile(config_, kFile, 32768);
    if (!saved) return true;
    const auto split = saved->rfind('\n', saved->size() - 2);
    Require(split != std::string::npos);
    const auto state = gbrowser::DecodeProxyPreference(saved->substr(0, split + 1));
    Require(state.choice == gbrowser::ProxyAction::Custom);
    uncertain_ = true;
    if (state.uncertain) return false;
    auto find = [&] { return std::find_if(options_.begin(), options_.end(),
                        [&](const auto& p) { return p.name == state.custom_name; }); };
    if (find() == options_.end() && !Import()) return false;
    const auto selected = find();
    if (selected == options_.end() || Record(*selected, false) != *saved) return false;
    return Select(static_cast<size_t>(selected - options_.begin()), write, matches);
  } catch (...) {
    writable_ = false;
    uncertain_ = true;
    return false;
  }
}
bool ProxyOptions::Select(size_t index, const Operation& write, const Operation& matches) {
  if (!writable_ || busy_ || index >= options_.size()) return false;
  busy_ = true;
  struct Finish { bool& busy; ~Finish() { busy = false; } } finish{busy_};
  const auto& next = options_[index];
  try {
    uncertain_ = true;
    if (!matches(next)) {
      AtomicWrite(config_, kFile, Record(next, true));
      if (!write(next) || !matches(next)) return false;
    }
    AtomicWrite(config_, kFile, Record(next, false));
    selected_ = next;
    uncertain_ = false;
    return true;
  } catch (...) { return false; }
}
int ProxyOptions::Current(const Operation& matches) const {
  if (busy_ || uncertain_ || !selected_ || !matches(*selected_)) return -1;
  auto it = std::find(options_.begin(), options_.end(), *selected_);
  return it == options_.end() ? -1 : static_cast<int>(it - options_.begin());
}
}  // namespace starryfish::linux_host
