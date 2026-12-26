#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include "profile_transfer.h"
#include "backup_crypto.h"
#include "checked_json.h"
#include "page_settings.h"
#include "profile_packet.h"
#include "profile_stage.h"
#include <algorithm>
#include <map>

namespace starryfish::mac {
namespace {
using gbrowser::BackupBytes;
using gbrowser::SensitiveBytes;
void Check(bool ok) { if (!ok) throw StorageFailure(); }
NSString* String(const std::string& value) {
  auto text = [[[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding] autorelease];
  Check(text != nil);
  return text;
}
std::string Text(id value, size_t limit = 65536) {
  Check([value isKindOfClass:[NSString class]]);
  auto bytes = [(NSString*)value dataUsingEncoding:NSUTF8StringEncoding];
  Check(bytes && bytes.length <= limit);
  return std::string(static_cast<const char*>(bytes.bytes), bytes.length);
}
NSDictionary* Object(id value) {
  Check([value isKindOfClass:[NSDictionary class]]);
  return value;
}
bool Flag(id value) {
  Check(value && CFGetTypeID((CFTypeRef)value) == CFBooleanGetTypeID());
  return [value boolValue];
}
NSArray* Origins() {
  return @[@"https://game.granbluefantasy.jp", @"http://game.granbluefantasy.jp",
           @"https://gbf.game.mbga.jp", @"http://gbf.game.mbga.jp",
           @"https://connect.mobage.jp", @"https://ssl.sp.mbga.jp"];
}

ProfileSettings DecodeProfile(const SensitiveBytes& data) {
  using namespace settings;
  // Parse authenticated bytes only. No archive-provided path, script, site or
  // extension payload is ever evaluated or written into a browser directory.
  Check(!data.bytes().empty() && data.bytes().size() <= gbrowser::kBackupPayloadLimit);
  std::string source(data.bytes().begin(), data.bytes().end());
  struct Wipe { std::string& s; ~Wipe() { gbrowser::backup_crypto::Erase(s.data(), s.size()); } } wipe{source};
  auto root = Object(CheckedJson(source, gbrowser::kBackupPayloadLimit));
  Check([@1 isEqual:root[@"version"]] && CFGetTypeID((CFTypeRef)root[@"version"]) != CFBooleanGetTypeID());
  Check([root[@"name"] isKindOfClass:[NSString class]] && [root[@"name"] length] <= 64);
  auto values = Object(root[@"settings"]);
  Check(values.count == 9);
  ProfileSettings s;
  s.window = DecodeWindowState(Text(values[@"window-layout.state"]));
  s.panes = DecodePaneState(Text(values[@"game-panes.state"]));
  DecodeWindowState(Text(values[@"tarou-window.state"]));
  s.dark = DecodeDarkAppearance(Text(values[@"appearance.state"]));
  s.alternate = DecodeBrowserLayout(Text(values[@"layout-choice.state"]));
  s.hide_loading = DecodeHiddenLoading(Text(values[@"loading-display.state"]));
  const auto cache = Text(values[@"static-cache.state"]);
  Check(cache == "STARRYFISH-CACHE-ON\n" || cache == "STARRYFISH-CACHE-OFF\n");
  s.cache = cache == "STARRYFISH-CACHE-ON\n";
  s.keys = gbrowser::characters::Decode(Text(values[@"shortcut-keys.state"]));
  s.skill = browser::DecodeSkillOverlay(Text(values[@"skill-overlay.state"])).value();
  s.proxy = gbrowser::DecodeProxyPreference(Text(root[@"proxy"]));
  auto sites = Object(root[@"sites"]);
  Check(sites.count == 6);
  for (NSString* origin in Origins()) Object(sites[origin]);
  NSArray* extensions = root[@"extensions"];
  Check([extensions isKindOfClass:[NSArray class]] && extensions.count == 4);
  for (id entry in extensions) {
    auto storage = Object(entry);
    Object(storage[@"local"]); Object(storage[@"sync"]); Object(storage[@"page"]);
  }
  NSDictionary* script = Object(extensions[3])[@"local"];
  if (id flags = script[@"starryfishScriptSettings"]) {
    auto options = Object(flags);
    s.scripts = {Flag(options[@"bookmarks"]), Flag(options[@"translation"])};
  }
  if (id extras = root[@"appleLayout"]) {
    auto layout = Object(extras);
    s.arcarum_floating = Flag(layout[@"floating"]);
    NSNumber* width = layout[@"width"];
    Check([width isKindOfClass:[NSNumber class]] && width.intValue >= 240 &&
          width.intValue <= 1000 && width.doubleValue == width.intValue);
    s.arcarum_width = width.intValue;
  }
  return s;
}
using Records = std::map<std::string, std::string>;
Records ToRecords(const ProfileSettings& s) {
  const auto& p = s.panes;
  auto scaled = [](int pixels, unsigned dpi, int low, int high) {
    return std::to_string(std::clamp((pixels * 96 + int(dpi)/2) / int(dpi), low, high));
  };
  auto bit = [](bool value) -> std::string { return value ? "1" : "0"; };
  const auto& w = s.window;
  return {
    {"desktop-import.state", "SF-DESKTOP-1\n"},
    {"proxy-choice.state", gbrowser::EncodeProxyPreference(s.proxy)},
    {"scripts.state", std::string(PageSettings::kFormat) + s.scripts.Encode()},
    {"settings/window.state", "SF-MAC-WINDOW-1\n" + scaled(w.width,w.dpi,640,10000) + " " +
        scaled(w.height,w.dpi,480,10000) + " " + bit(s.dark) + " " + bit(s.alternate) + "\n"},
    {"settings/panes.state", "SF-MAC-PANES-1\n" + bit(p.dual) + " " + scaled(p.game_width,p.game_dpi,0,10000) + "\n"},
    {"settings/crop.state", "SF-MAC-CROP-2\n" + bit(!p.moba_visible) + " " + bit(p.secondary_menu_hidden) + " " +
        scaled(p.secondary_menu_width,p.secondary_menu_dpi,0,8192) + "\n"},
    {"settings/helpers.state", "SF-MAC-HELPERS-1\n" + bit(p.tarou) + " " + bit(p.tarou_detached) + " " +
        (p.tarou_width ? scaled(p.tarou_width,p.tarou_dpi,240,1000) : "380") + "\n" + bit(p.arcarum) + " " +
        bit(s.arcarum_floating) + " " + std::to_string(s.arcarum_width) + "\n"},
    {"settings/display.state", "SF-MAC-DISPLAY-1\n" + bit(s.hide_loading) + "\n"},
    {"settings/cache.state", s.cache ? "STARRYFISH-CACHE-ON\n" : "STARRYFISH-CACHE-OFF\n"},
    {"settings/skill-overlay.state", browser::EncodeSkillOverlay(s.skill)},
    {"settings/game-keys.state", gbrowser::characters::Encode(s.keys)}
  };
}
}  // namespace

SensitiveBytes EncodeProfile(const std::string& name, const ProfileSettings& s) {
  using namespace settings;
  Check(String(name).length <= 64);
  NSDictionary* values = @{
    @"window-layout.state":String(EncodeWindowState(s.window)),
    @"tarou-window.state":String(EncodeWindowState({})),
    @"game-panes.state":String(EncodePaneState(s.panes)),
    @"appearance.state":String(EncodeDarkAppearance(s.dark)),
    @"layout-choice.state":String(EncodeBrowserLayout(s.alternate)),
    @"loading-display.state":String(EncodeHiddenLoading(s.hide_loading)),
    @"static-cache.state":s.cache ? @"STARRYFISH-CACHE-ON\n" : @"STARRYFISH-CACHE-OFF\n",
    @"skill-overlay.state":String(browser::EncodeSkillOverlay(s.skill)),
    @"shortcut-keys.state":String(gbrowser::characters::Encode(s.keys))};
  auto sites = [NSMutableDictionary dictionary];
  for (NSString* origin in Origins()) sites[origin] = @{};
  auto empty = @{@"local":@{}, @"sync":@{}, @"page":@{}};
  auto flags = @{@"bookmarks":@(s.scripts.bookmarks), @"translation":@(s.scripts.translation)};
  auto scripts = @{@"local":@{@"starryfishScriptSettings":flags}, @"sync":@{}, @"page":@{}};
  auto root = @{@"version":@1, @"name":String(name), @"settings":values,
      @"appleLayout":@{@"floating":@(s.arcarum_floating), @"width":@(s.arcarum_width)},
      @"proxy":String(gbrowser::EncodeProxyPreference(s.proxy)),
      @"extensions":@[empty, empty, empty, scripts], @"sites":sites, @"cookies":@[]};
  auto json = [NSJSONSerialization dataWithJSONObject:root options:0 error:nil];
  Check(json && json.length && json.length <= gbrowser::kBackupPayloadLimit);
  auto bytes = static_cast<const uint8_t*>(json.bytes);
  return SensitiveBytes(BackupBytes(bytes, bytes+json.length));
}
std::string ImportProfile(ProfileStore& store, const std::string& name, const SensitiveBytes& data) {
  const auto records = ToRecords(DecodeProfile(data));
  return store.CreatePrepared(name, [&](gbrowser::NewProfileStage& stage) {
    for (const auto& [path, value] : records)
      stage.Write(path, SensitiveBytes(BackupBytes(value.begin(), value.end())));
  }, [&](const gbrowser::NewProfileStage& stage) {
    if (stage.file_count() != records.size()) return false;
    for (const auto& [path, value] : records)
      if (stage.Read(path).bytes() != BackupBytes(value.begin(), value.end())) return false;
    return true;
  });
}
std::shared_ptr<PrivateDirectory> SettingsDirectory(const std::shared_ptr<PrivateDirectory>& root,
                                                    const std::shared_ptr<PrivateDirectory>& profile) {
  const auto marker = profile->Read("desktop-import.state");
  if (!marker) return root;
  Check(*marker == "SF-DESKTOP-1\n");
  return std::make_shared<PrivateDirectory>(profile->path() / "settings");
}

TransferResult TransferDialog(ProfileStore& store, const ProfileSettings& current, bool importing,
                              const std::function<bool()>& available) {
  @autoreleasepool {
    NSSavePanel* panel = importing ? [NSOpenPanel openPanel] : [NSSavePanel savePanel];
    if (importing) {
      auto open = (NSOpenPanel*)panel;
      open.resolvesAliases = NO; open.allowsMultipleSelection = NO; open.canChooseDirectories = NO;
    } else panel.nameFieldStringValue = @"StarryFish.sfprofile";
    panel.allowedContentTypes = @[[UTType typeWithFilenameExtension:@"sfprofile"]];
    if ([panel runModal] != NSModalResponseOK || !available()) return {};
    Check(panel.URL.isFileURL && [panel.URL.pathExtension.lowercaseString isEqualToString:@"sfprofile"]);
    std::filesystem::path path(panel.URL.fileSystemRepresentation);
    if (!importing) gbrowser::ValidateBackupDestination(path);
    auto prompt = [[[NSAlert alloc] init] autorelease];
    prompt.messageText = importing ? @"导入为新资料" : @"加密导出当前资料";
    prompt.informativeText = @"迁移窗口与助手布局、显示与缓存开关、游戏快捷键、技能 CD、代理选择和书签与汉化开关。登录状态、代理服务器配置及助手内部数据不会迁移。\n请使用 12 至 256 个字符的迁移密码。";
    auto view = [[[NSView alloc] initWithFrame:NSMakeRect(0,0,350,68)] autorelease];
    auto field = [[[NSSecureTextField alloc] initWithFrame:NSMakeRect(0,36,350,26)] autorelease];
    NSTextField* second = importing ? [[[NSTextField alloc] initWithFrame:NSMakeRect(0,2,350,26)] autorelease]
                                  : [[[NSSecureTextField alloc] initWithFrame:NSMakeRect(0,2,350,26)] autorelease];
    field.placeholderString = @"迁移密码";
    second.placeholderString = importing ? @"新资料名称" : @"再次输入迁移密码";
    [view addSubview:field]; [view addSubview:second]; prompt.accessoryView = view;
    prompt.window.initialFirstResponder = field;
    [prompt addButtonWithTitle:importing ? @"导入" : @"加密导出"]; [prompt addButtonWithTitle:@"取消"];
    const bool ok = [prompt runModal] == NSAlertFirstButtonReturn && available();
    NSString* phrase = field.stringValue;
    const bool valid = ok && packet::PasswordLength(phrase.length) &&
                       (importing || [phrase isEqualToString:second.stringValue]);
    const auto name = importing && ok ? Text(second.stringValue) : std::string{};
    BackupBytes raw(valid ? phrase.length*2 : 0);
    if (valid) [phrase getCharacters:reinterpret_cast<unichar*>(raw.data()) range:NSMakeRange(0,phrase.length)];
    SensitiveBytes password(std::move(raw));
    field.stringValue = @""; second.stringValue = @"";
    if (!ok) return {};
    Check(valid);
    if (importing) return {true, ImportProfile(store, name, gbrowser::ReadProfileArchive(path,password))};
    for (const auto& profile : store.profiles()) if (profile.id == store.selected()) {
      gbrowser::WriteProfileArchive(path, EncodeProfile(profile.name, current), password);
      return {true, {}};
    }
    throw StorageFailure();
  }
}
}  // namespace starryfish::mac
