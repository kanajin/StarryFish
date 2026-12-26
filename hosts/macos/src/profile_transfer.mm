#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include "profile_transfer.h"
#include "backup_crypto.h"
#include "bundled_extensions.h"
#include "closed_extension_store.h"
#include "closed_leveldb.h"
#include "closed_local_storage.h"
#include "proxy_state.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <libproc.h>
#include <set>
#include <sys/stat.h>
#include <unistd.h>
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

NSDictionary* Parse(const SensitiveBytes& data) {
  // Only logical JSON records cross the host boundary. Paths and component
  // identities are always derived from the destination installation.
  Check(!data.bytes().empty() && data.bytes().size() <= gbrowser::kBackupPayloadLimit);
  std::string source(data.bytes().begin(), data.bytes().end());
  struct Wipe { std::string& s; ~Wipe() { gbrowser::backup_crypto::Erase(s.data(), s.size()); } } wipe{source};
  return Object(CheckedJson(source, gbrowser::kBackupPayloadLimit));
}
SensitiveBytes Serialize(NSDictionary* value) {
  auto json = [NSJSONSerialization dataWithJSONObject:value options:0 error:nil];
  Check(json && json.length && json.length <= gbrowser::kBackupPayloadLimit);
  auto bytes = static_cast<const uint8_t*>(json.bytes);
  return SensitiveBytes(BackupBytes(bytes, bytes+json.length));
}
ProfileSettings DecodeProfile(NSDictionary* root) {
  using namespace settings;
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
  return Serialize(root);
}
namespace {
using Roles = std::array<std::string,4>;
Roles Extensions(const HelperIds& helpers) {
  Roles ids{kZeroOmegaId,helpers[0],helpers[1],kScriptsId};
  std::set<std::string> unique;
  for (const auto& id : ids) if (!id.empty())
    Check(id.size()==32 && id.find_first_not_of("abcdefghijklmnop")==id.npos && unique.insert(id).second);
  return ids;
}
NSString* Utf16(const SensitiveBytes& data) {
  Check(data.bytes().size()%2==0);
  auto value = [[[NSString alloc] initWithCharacters:reinterpret_cast<const unichar*>(data.bytes().data())
                                               length:data.bytes().size()/2] autorelease];
  Check(value!=nil);
  return value;
}
SensitiveBytes Utf16Bytes(NSString* text) {
  Check([text isKindOfClass:[NSString class]] && text.length <= gbrowser::kBackupPayloadLimit/2);
  BackupBytes result(text.length*2);
  if (!result.empty()) [text getCharacters:reinterpret_cast<unichar*>(result.data()) range:NSMakeRange(0,text.length)];
  return SensitiveBytes(std::move(result));
}
bool GameSetting(NSString* key) {
  return [@[@"gbf-bookmark:data", @"gbf-bookmark:config", @"blhxfy:setting"] containsObject:key];
}
bool GameOrigin(NSString* origin) {
  return [origin isEqual:@"https://game.granbluefantasy.jp"] || [origin isEqual:@"https://gbf.game.mbga.jp"];
}
constexpr const char* folders[] = {"Local Extension Settings", "Sync Extension Settings"};
NSString* Area(size_t index) { return index ? @"sync" : @"local"; }
bool Exists(const PrivateDirectory& root, const std::string& name) {
  root.Verify();
  struct stat info{};
  if (fstatat(root.fd(),name.c_str(),&info,AT_SYMLINK_NOFOLLOW)) { Check(errno==ENOENT); return false; }
  Check(S_ISDIR(info.st_mode));
  return true;
}
struct RestorePlan {
  struct Store { size_t area, role; SensitiveBytes data; };
  std::vector<Store> stores;
  std::vector<ClosedLocalStorageArea> pages;
  bool omega = false;
  void Page(const std::string& origin, NSDictionary* values, bool game) {
    Check(values.count<=16384);
    ClosedLocalStorageArea page{origin,{}};
    for (NSString* key in values) {
      if (game && !GameSetting(key)) continue;
      Check([key isKindOfClass:[NSString class]] && key.length<=8192);
      page.items.push_back({Utf16Bytes(key),Utf16Bytes(values[key])});
    }
    if (!page.items.empty()) pages.push_back(std::move(page));
  }
  void Load(NSDictionary* document, const Roles& ids) {
    NSArray* extensions = document[@"extensions"];
    for (size_t i=0; i<ids.size(); ++i) {
      NSDictionary* entry = extensions[i];
      NSDictionary* page = entry[@"page"];
      if (page.count) {
        Check(!ids[i].empty());
        Page("chrome-extension://"+ids[i],page,false);
        omega |= i==0;
      }
      for (size_t area=0; area<2; ++area) {
        NSDictionary* items = entry[Area(area)];
        if (!items.count) continue;
        // This host registers page scripts statically from scripts.state.
        if (i==3 && !area && items.count==1 && items[@"starryfishScriptSettings"]) continue;
        Check(!ids[i].empty());
        stores.push_back({area,i,Serialize(items)});
        omega |= i==0;
      }
    }
    NSDictionary* sites = document[@"sites"];
    for (NSString* origin in Origins()) if (GameOrigin(origin)) Page(Text(origin),sites[origin],true);
  }
  bool empty() const { return pages.empty() && stores.empty(); }
  void Write(const PrivateDirectory& profile, const Roles& ids) const {
    // Destinations are derived solely from the installed, verified roles.
    auto browser = std::make_shared<PrivateDirectory>(profile.path()/"Browser");
    Check(browser->Empty());
    browser->CreateChild("Default");
    PrivateDirectory target(browser->path()/"Default");
    // Chromium's own schema uses spaces. The normal application leaf policy
    // intentionally forbids them. Only these three literal directory names
    // can be created, each exactly once under this new, pinned Default.
    auto fresh = [&](const char* folder) {
      target.Verify();
      Check(!mkdirat(target.fd(),folder,0700) && !fsync(target.fd()));
      target.Verify();
      return std::make_unique<PrivateDirectory>(target.path()/folder);
    };
    std::array<std::unique_ptr<PrivateDirectory>,2> parents;
    for (const auto& store : stores) {
      auto& parent = parents.at(store.area);
      if (!parent) parent = fresh(folders[store.area]);
      WriteNewExtensionStore(*parent,ids.at(store.role),store.data);
    }
    if (!pages.empty()) {
      auto parent = fresh("Local Storage");
      WriteNewLocalStorage(*parent,"leveldb",pages);
    }
    target.Verify(); browser->Verify();
  }
};
}  // namespace

SensitiveBytes CollectClosedSettings(ProfileStore& store, const ExportRequest& request) {
  @autoreleasepool {
    store.CheckReadOnly();
    Check(store.selected()==request.selected);
    const auto ids = Extensions(request.helpers);
    auto profile = store.OpenProfile(request.selected);
    auto browser = std::make_shared<PrivateDirectory>(profile->path()/"Browser");
    if (!Exists(*browser,"Default")) return SensitiveBytes(BackupBytes(request.settings.bytes()));
    PrivateDirectory root(browser->path()/"Default");
    NSMutableDictionary* document = [[Parse(request.settings) mutableCopy] autorelease];
    DecodeProfile(document);
    auto entries = [NSMutableArray array];
    auto origins = [NSMutableDictionary dictionary];
    auto sites = [NSMutableDictionary dictionary];
    for (NSString* origin in Origins()) {
      sites[origin]=[NSMutableDictionary dictionary];
      if (GameOrigin(origin)) origins[origin]=sites[origin];
    }
    std::vector<std::unique_ptr<ClosedLevelDb>> held;
    auto open = [&](const std::filesystem::path& path) -> const ClosedLevelDb& {
      held.push_back(std::make_unique<ClosedLevelDb>(path));
      return *held.back();
    };
    for (size_t i=0; i<ids.size(); ++i) {
      auto entry = [NSMutableDictionary dictionaryWithDictionary:@{@"local":@{},@"sync":@{},@"page":[NSMutableDictionary dictionary]}];
      [entries addObject:entry];
      if (ids[i].empty()) continue;
      origins[String("chrome-extension://"+ids[i])] = entry[@"page"];
      for (size_t area=0; area<2; ++area) {
        if (!Exists(root,folders[area])) continue;
        PrivateDirectory parent(root.path()/folders[area]);
        if (!Exists(parent,ids[i])) continue;
        entry[Area(area)] = Parse(ReadClosedExtensionStore(open(parent.path()/ids[i])));
      }
    }
    NSDictionary* flags = document[@"extensions"][3][@"local"];
    NSMutableDictionary* script = entries[3];
    NSMutableDictionary* local = [[script[@"local"] mutableCopy] autorelease];
    [local addEntriesFromDictionary:flags]; script[@"local"]=local;
    if (Exists(root,"Local Storage")) {
      PrivateDirectory storage(root.path()/"Local Storage");
      if (Exists(storage,"leveldb")) {
        for (const auto& area : ReadClosedLocalStorage(open(storage.path()/"leveldb"))) {
          auto origin = String(area.storage_key);
          NSMutableDictionary* page = origins[origin];
          if (!page) continue;
          for (const auto& item : area.items) {
            auto key = Utf16(item.key_utf16le);
            if (GameOrigin(origin) && !GameSetting(key)) continue;
            Check(key.length<=8192 && !page[key] && page.count<16384);
            page[key]=Utf16(item.value_utf16le);
          }
        }
      }
    }
    for (const auto& db : held) db->Verify();
    root.Verify(); browser->Verify(); store.CheckReadOnly();
    document[@"extensions"]=entries; document[@"sites"]=sites;
    return Serialize(document);
  }
}

std::string ImportProfile(ProfileStore& store, const std::string& name, const SensitiveBytes& data,
                          const HelperIds& helpers, bool components) {
  auto document = Parse(data);
  auto records = ToRecords(DecodeProfile(document));
  const auto ids = Extensions(helpers);
  RestorePlan plan;
  if (components) plan.Load(document,ids);
  if (!plan.empty()) {
    records.emplace("components.required","SF-IMPORT-1\n");
    if (!plan.omega) records.emplace("zeroomega-initialization.prepared","");
  }
  const auto created = store.CreatePrepared(name, [&](gbrowser::NewProfileStage& stage) {
    for (const auto& [path, value] : records)
      stage.Write(path, SensitiveBytes(BackupBytes(value.begin(), value.end())));
  }, [&](const gbrowser::NewProfileStage& stage) {
    if (stage.file_count() != records.size()) return false;
    for (const auto& [path, value] : records)
      if (stage.Read(path).bytes() != BackupBytes(value.begin(), value.end())) return false;
    return true;
  });
  if (!plan.empty()) {
    try {
      auto profile = store.OpenProfile(created);
      EnsureBundledExtensionIdentity(*profile);
      plan.Write(*profile,ids);
      profile->CreateFile("components.verified","SF-IMPORT-1\n");
    } catch (...) {
      store.Retire(created);
      throw;
    }
  }
  return created;
}
std::shared_ptr<PrivateDirectory> SettingsDirectory(const std::shared_ptr<PrivateDirectory>& root,
                                                    const std::shared_ptr<PrivateDirectory>& profile) {
  const auto marker = profile->Read("desktop-import.state");
  if (!marker) return root;
  Check(*marker == "SF-DESKTOP-1\n");
  return std::make_shared<PrivateDirectory>(profile->path() / "settings");
}

TransferResult TransferDialog(ProfileStore& store, const ProfileSettings& current, bool importing,
                              const std::function<bool()>& available, const HelperIds& helpers,
                              const ExportRequest* closed) {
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
    prompt.informativeText = importing ?
        @"仅导入来自可信设备的文件。组件数据可能含代理服务器和汉化服务设置。若未安装对应助手，可选择只恢复宿主设置。需重新登录游戏。" :
        closed ? @"导出布局、快捷键、组件配置、书签和汉化设置。可能含私密代理与服务配置，请妥善保管。登录态不迁移。请设置 12 至 256 个字符的密码。" :
                 @"仅导出窗口与助手布局、显示与缓存开关、快捷键、技能 CD、代理选择和脚本开关。请设置 12 至 256 个字符的密码。";
    auto view = [[[NSView alloc] initWithFrame:NSMakeRect(0,0,350,importing ? 98 : 68)] autorelease];
    auto include = [NSButton checkboxWithTitle:@"恢复组件配置、书签和汉化设置" target:nil action:nil];
    if (importing) {
      include.frame = NSMakeRect(0,68,350,24); include.state=NSControlStateValueOn;
      [view addSubview:include];
    }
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
    if (importing) return {true, ImportProfile(store, name, gbrowser::ReadProfileArchive(path,password),
                                               helpers, include.state==NSControlStateValueOn)};
    if (closed) {
      auto payload = CollectClosedSettings(store,*closed);
      gbrowser::WriteProfileArchive(path,payload,password);
      return {true,{}};
    }
    for (const auto& profile : store.profiles()) if (profile.id == store.selected()) {
      gbrowser::WriteProfileArchive(path, EncodeProfile(profile.name, current), password);
      return {true, {}};
    }
    throw StorageFailure();
  }
}

// The reader is a fresh process after CEF shutdown. Only the host's settings
// and role IDs cross this anonymous pipe. The user chooses the destination
// and enters the passphrase in the reader, never in argv or a temporary file.
bool RunExportReader(const ExportRequest& request) {
  @autoreleasepool {
    auto task = [[[NSTask alloc] init] autorelease];
    auto pipe = [NSPipe pipe];
    task.executableURL = NSBundle.mainBundle.executableURL;
    task.arguments = @[@"--export-closed-settings"];
    task.standardInput = pipe;
    auto message = Serialize(@{@"id":String(request.selected),
        @"helpers":@[String(request.helpers[0]),String(request.helpers[1])],
        @"settings":Parse(request.settings)});
    if (message.bytes().size()>262144 ||
        fcntl(pipe.fileHandleForWriting.fileDescriptor,F_SETNOSIGPIPE,1) ||
        ![task launchAndReturnError:nil]) return false;
    auto bytes = [NSData dataWithBytesNoCopy:const_cast<uint8_t*>(message.bytes().data())
                                      length:message.bytes().size() freeWhenDone:NO];
    bool sent = [pipe.fileHandleForWriting writeData:bytes error:nil];
    [pipe.fileHandleForWriting closeFile];
    [task waitUntilExit];
    return sent && task.terminationReason==NSTaskTerminationReasonExit && task.terminationStatus==0;
  }
}
int InteractiveExportReader() {
  char self[PROC_PIDPATHINFO_MAXSIZE]{}, parent[PROC_PIDPATHINFO_MAXSIZE]{};
  struct stat input{};
  if (proc_pidpath(getpid(),self,sizeof(self))<=0 || proc_pidpath(getppid(),parent,sizeof(parent))<=0 ||
      std::strcmp(self,parent)!=0 || fstat(STDIN_FILENO,&input) || !S_ISFIFO(input.st_mode)) return 2;
  try {
    BackupBytes data;
    uint8_t buffer[4096];
    for (;;) {
      const auto n = read(STDIN_FILENO,buffer,sizeof(buffer));
      if (n<0 && errno==EINTR) continue;
      if (!n) break;
      Check(n>0 && data.size()+n<=262144);
      data.insert(data.end(),buffer,buffer+n);
    }
    auto message = Parse(SensitiveBytes(std::move(data)));
    NSArray* helpers = message[@"helpers"];
    Check([helpers isKindOfClass:[NSArray class]] && helpers.count==2);
    ExportRequest request{Text(message[@"id"]),{Text(helpers[0]),Text(helpers[1])},
                          Serialize(Object(message[@"settings"]))};
    Extensions(request.helpers);
    NSArray<NSURL*>* paths = [NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory
                                                                 inDomains:NSUserDomainMask];
    Check(paths.count>0);
    auto root = std::filesystem::path(paths.firstObject.fileSystemRepresentation)/"StarryFish";
    auto store = ProfileStore::OpenExistingReadOnly(root);
    Check(store->selected()==request.selected);
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    [NSApp activateIgnoringOtherApps:YES];
    auto result = TransferDialog(*store,{},false,[]{return true;},request.helpers,&request);
    if (result.completed) {
      auto alert = [[[NSAlert alloc] init] autorelease];
      alert.messageText = @"加密资料已导出，关闭提示后会重新打开浏览器。";
      [alert runModal];
    }
    return 0;
  } catch (...) { return 2; }
}
}  // namespace starryfish::mac
