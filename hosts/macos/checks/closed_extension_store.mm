#include "closed_extension_store.h"
#include "bundled_extensions.h"
#include "closed_leveldb.h"
#include "fixture_fingerprint.h"
#include "local_store.h"
#include "checked_json.h"
#include "leveldb/db.h"
#include <CommonCrypto/CommonDigest.h>
#include <cerrno>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <map>
#include <source_location>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
namespace {
void Check(bool value, const std::source_location where = std::source_location::current()) { if (!value) throw std::runtime_error("synthetic closed storage check failed at " + std::to_string(where.line())); }
template<class F> void Rejected(F operation) {
  bool failed = false; try { operation(); } catch (const std::exception&) { failed = true; } Check(failed);
}
struct Temporary {
  fs::path path;
  Temporary() { char name[] = "/private/tmp/sf-closed-storage-XXXXXX"; auto p = mkdtemp(name); Check(p); path = p; }
  ~Temporary() { fs::remove_all(path); } // Only this test's freshly created fixture.
};
std::unique_ptr<leveldb::DB> Create(const fs::path& path, const std::map<std::string, std::string>& values, bool compact) {
  leveldb::Options options; options.create_if_missing = true; options.compression = leveldb::kSnappyCompression;
  leveldb::DB* raw = nullptr; Check(leveldb::DB::Open(options, path.string(), &raw).ok());
  std::unique_ptr<leveldb::DB> db(raw);
  leveldb::WriteOptions write; write.sync = true;
  for (const auto& [key, value] : values) Check(db->Put(write, key, value).ok());
  Check(db->Put(write, "deleted", "123").ok() && db->Delete(write, "deleted").ok());
  if (compact) db->CompactRange(nullptr, nullptr);
  return db;
}
std::map<std::string, std::string> Files(const fs::path& path) {
  std::map<std::string, std::string> result;
  for (const auto& entry : fs::directory_iterator(path)) {
    std::ifstream input(entry.path(), std::ios::binary);
    result.emplace(entry.path().filename().string(), std::string(std::istreambuf_iterator<char>(input), {}));
  }
  return result;
}
NSDictionary* Decode(const gbrowser::SensitiveBytes& value) {
  return starryfish::mac::CheckedJson(std::string(value.bytes().begin(), value.bytes().end()), gbrowser::kBackupPayloadLimit);
}
NSDictionary* Expected(const std::map<std::string, std::string>& values) {
  NSMutableDictionary* result = [NSMutableDictionary dictionary];
  for (const auto& [key, json] : values) {
    NSString* name = [[[NSString alloc] initWithBytes:key.data() length:key.size() encoding:NSUTF8StringEncoding] autorelease];
    Check(name); result[name] = starryfish::mac::CheckedJson(json, gbrowser::kBackupPayloadLimit);
  }
  return result;
}
fs::path FixtureStore(const fs::path& root) {
  starryfish::mac::PrivateDirectory directory(root);
  Check(directory.Read("starryfish-p0-synthetic") == "StarryFish synthetic storage guard mock-keychain v1\n");
  const auto extension = (root / "GuardExtension").string();
  unsigned char digest[CC_SHA256_DIGEST_LENGTH]; CC_SHA256(extension.data(), extension.size(), digest);
  std::string id;
  for (size_t i = 0; i < 16; ++i) { id += 'a' + (digest[i] >> 4); id += 'a' + (digest[i] & 15); }
  return root / "Default/Local Extension Settings" / id;
}
void OmegaStore(const fs::path& input,const fs::path& output,bool verify) {
  using namespace starryfish::mac;
  PrivateDirectory source(input),target(output); constexpr char marker[]="StarryFish synthetic P0 mock-keychain v2";
  Check(source.Read("starryfish-p0-synthetic")==std::string(marker,sizeof(marker)) &&
      target.Read("starryfish-p0-synthetic")=="StarryFish synthetic IndexedDB mock-keychain v1\n" &&
      target.Read("indexeddb-logical-ready")=="StarryFish synthetic ZeroOmega logical image v1\n" &&
      target.Read("indexeddb-logical-restored")=="StarryFish synthetic ZeroOmega logical restored v1\n");
  Check(source.path()!=target.path() && source.path().string().rfind(target.path().string()+'/',0)!=0 && target.path().string().rfind(source.path().string()+'/',0)!=0);
  Check(target.Read("source-extension-key")==kZeroOmegaKey); const std::string id=kZeroOmegaId;
  PrivateDirectory inventory(source.path()/"Default/Local Extension Settings"); Check(inventory.Entries()==std::vector<std::string>{id});
  const auto before=FixtureFingerprint(source.path()),target_before=verify ? FixtureFingerprint(target.path()) : std::string();
  const auto logical=ReadClosedExtensionStore(inventory.path()/id); auto data=Decode(logical); NSDictionary* profile=data[@"+starryfish-synthetic-auth"];
  Check([data[@"starryfishP0"] isEqual:@"synthetic-sentinel"] && [profile isKindOfClass:[NSDictionary class]]);
  NSDictionary* proxy=profile[@"fallbackProxy"],*auth=profile[@"auth"];
  Check([proxy isKindOfClass:[NSDictionary class]] && [auth isKindOfClass:[NSDictionary class]]); NSDictionary* credentials=auth[@"fallbackProxy"];
  Check([credentials isKindOfClass:[NSDictionary class]] && [profile[@"name"] isEqual:@"starryfish-synthetic-auth"] && [profile[@"profileType"] isEqual:@"FixedProfile"] &&
      [proxy[@"scheme"] isEqual:@"http"] && [proxy[@"host"] isEqual:@"127.0.0.1"] &&
      [credentials[@"username"] isEqual:@"synthetic-user"] && [credentials[@"password"] isEqual:@"synthetic-password"]);
  NSNumber* number=proxy[@"port"];
  Check([number isKindOfClass:[NSNumber class]] && CFGetTypeID((__bridge CFTypeRef)number)!=CFBooleanGetTypeID() && [number doubleValue]==[number intValue] && [number intValue]>1024 && [number intValue]<=65535);
  const auto port=std::to_string([number intValue]); PrivateDirectory browser(target.path()/"Default");
  if (!verify) {
    Check(!target.Read("zeroomega-storage-restored") && !target.Read("expected-proxy-port")); struct stat existing{};
    Check(fstatat(browser.fd(),"Local Extension Settings",&existing,AT_SYMLINK_NOFOLLOW) && errno==ENOENT);
    Check(!mkdirat(browser.fd(),"Local Extension Settings",0700) && !fsync(browser.fd())); PrivateDirectory settings(browser.path()/"Local Extension Settings");
    WriteNewExtensionStore(settings,id,logical);
    const auto rebuilt=ReadClosedExtensionStore(settings.path()/id); Check(rebuilt.bytes()==logical.bytes() && !fs::equivalent(inventory.path()/id/"CURRENT",settings.path()/id/"CURRENT"));
    target.CreateFile("expected-proxy-port",port); target.CreateFile("zeroomega-storage-restored","StarryFish synthetic ZeroOmega storage restored v1\n");
  } else {
    Check(target.Read("zeroomega-storage-restored")=="StarryFish synthetic ZeroOmega storage restored v1\n" && target.Read("expected-proxy-port")==port);
    const auto rebuilt=ReadClosedExtensionStore(browser.path()/"Local Extension Settings"/id); auto after=Decode(rebuilt);
    Check([after[@"starryfishP0"] isEqual:data[@"starryfishP0"]] && [after[@"+starryfish-synthetic-auth"] isEqual:profile]);
    for (NSString* key in data) if ([key hasPrefix:@"__starryfish"]) Check([after[key] isEqual:data[key]]);
    Check(FixtureFingerprint(target.path())==target_before);
  }
  Check(FixtureFingerprint(source.path())==before);
  std::cout<<"RESTORE omega_storage_verified=1\nRESTORE source_unchanged=1\nPASS fixed synthetic ZeroOmega logical storage; no product capability\n";
}
}
int main(int argc, char** argv) { @autoreleasepool { try {
  umask(0077);
  if (argc==4 && (std::string(argv[2])=="omega-rebuild" || std::string(argv[2])=="omega-check")) {
    OmegaStore(fs::path(argv[1]),fs::path(argv[3]),std::string(argv[2])=="omega-check"); return 0;
  }
  if (argc == 4 || argc == 5) {
    const auto path = FixtureStore(fs::path(argv[1]));
    if (argc == 4 && std::string(argv[2]) == "rebuild") {
      starryfish::mac::PrivateDirectory source(argv[1]), destination(argv[3]);
      Check(destination.Empty() && destination.path() != source.path() && destination.path().string().rfind(source.path().string() + '/', 0) != 0 && source.path().string().rfind(destination.path().string() + '/', 0) != 0);
      const auto before = starryfish::mac::FixtureFingerprint(path); const auto logical = starryfish::mac::ReadClosedExtensionStore(path);
      destination.CreateFile("starryfish-p0-synthetic", "StarryFish synthetic storage guard mock-keychain v1\n");
      destination.CreateChild("GuardExtension"); starryfish::mac::PrivateDirectory old_extension(source.path() / "GuardExtension"), extension(destination.path() / "GuardExtension");
      Check(old_extension.Entries().size() == 4);
      for (const std::string file : {"manifest.json", "control.html", "worker.js", "page.js"}) { const auto bytes = old_extension.Read(file); Check(bytes.has_value()); extension.CreateFile(file, *bytes); }
      destination.CreateChild("Default"); starryfish::mac::PrivateDirectory browser(destination.path() / "Default");
      Check(!mkdirat(browser.fd(), "Local Extension Settings", 0700) && !fsync(browser.fd()));
      const auto target = FixtureStore(destination.path()); starryfish::mac::PrivateDirectory settings(target.parent_path());
      Check(target.filename() != path.filename()); starryfish::mac::WriteNewExtensionStore(settings, target.filename().string(), logical);
      Check(starryfish::mac::FixtureFingerprint(path) == before && !fs::equivalent(path / "CURRENT", target / "CURRENT"));
      destination.CreateFile("extension-storage-restored", "StarryFish synthetic extension logical restore v1\n");
      std::cout << "RESTORE identity_rebound=1\nPASS independent logical extension DB rebuilt; source unchanged\n"; return 0;
    }
    if (argc == 4) {
      Check(std::string(argv[2]) == "busy");
      const int fd = open((path / "LOCK").c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC);
      Check(fd >= 0); struct flock lock{}; lock.l_type = F_WRLCK; lock.l_whence = SEEK_SET;
      const bool owner = !fcntl(fd, F_GETLK, &lock) && lock.l_type == F_WRLCK && lock.l_pid == std::stoi(argv[3]);
      close(fd); Check(owner);
      Rejected([&] { (void)starryfish::mac::ReadClosedExtensionStore(path); });
      std::cout << "PASS live Chromium database owner verified and read rejected\n"; return 0;
    }
    const auto original = Files(path);
    auto value = starryfish::mac::ReadClosedExtensionStore(path); auto data = Decode(value);
    Check([data[@"workerStarts"] intValue] == std::stoi(argv[2]) && [data[@"pageStarts"] intValue] == std::stoi(argv[3]));
    Check(std::string(argv[4]) == "fixture");
    Check([data[@"payload"] isEqual:@{@"unicode":@"中文🍀", @"nested":@[@YES,[NSNull null],@1.5,@[]], @"nul":@"a\0b"}]);
    Check([data[@"bulk"] isEqualToString:[@"" stringByPaddingToLength:5*1024*1024 withString:@"x" startingAtIndex:0]]);
    Check(data[@""] == [NSNull null]);
    const bool truncated = !data[@"nul-key\0end"] && [data[@"nul-key"] isEqualToString:@"nul-value\0end"];
    std::cout << "OBS api_nul_key_truncated=" << truncated << '\n'; Check(truncated);
    Check([data[@"__proto__"] isEqual:@{@"safe":@YES}]);
    Check([data[@"types"] count] == 12);
    Check(CFGetTypeID((__bridge CFTypeRef)data[@"types"][0]) == CFBooleanGetTypeID() && CFGetTypeID((__bridge CFTypeRef)data[@"types"][2]) != CFBooleanGetTypeID());
    Check(Files(path) == original);
    std::cout << "PASS actual Chromium logical values and unchanged source files\n"; return 0;
  }
  Check(argc == 1); Temporary temporary;
  const std::map<std::string, std::string> values{{"", "null"}, {std::string("key\0\n\"\\", 7), "[true,{},[],1.5]"},
    {"unicode-中文🍀", "{\"value\":\"中文🍀\\u0000end\"}"}, {"__proto__", "{\"safe\":true}"},
    {"literal-lexemes", "{ \"text\": \"},:[\\\"\", \"values\": [-0.0,1e+07,1.234567890123456789,5e-324,1.7976931348623157e308] }"}};
  for (bool compact : {false, true}) {
    const auto path = temporary.path / (compact ? "table" : "log");
    auto db = Create(path, values, compact);
    const auto child = fork(); Check(child >= 0);
    if (!child) { try { Rejected([&] { (void)starryfish::mac::ReadClosedExtensionStore(path); }); _exit(0); } catch (...) { _exit(1); } }
    int status = 0; Check(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    db.reset(); const auto original = Files(path);
    const auto first = starryfish::mac::ReadClosedExtensionStore(path); const auto second = starryfish::mac::ReadClosedExtensionStore(path);
    Check(first.bytes() == second.bytes() && [Decode(first) isEqual:Expected(values)] && Files(path) == original);
    const auto fingerprint = starryfish::mac::FixtureFingerprint(path); starryfish::mac::PrivateDirectory parent(temporary.path);
    const std::string leaf = compact ? "rebuilt-table" : "rebuilt-log";
    starryfish::mac::WriteNewExtensionStore(parent, leaf, first); size_t count = 0;
    starryfish::mac::ReadClosedLevelDb(temporary.path / leaf, [&](std::string_view key, std::string_view value) {
      const auto found = values.find(std::string(key)); Check(found != values.end() && found->second == value); ++count;
    });
    Check(count == values.size() && !fs::equivalent(path / "CURRENT", temporary.path / leaf / "CURRENT") && starryfish::mac::FixtureFingerprint(path) == fingerprint);
    const auto saved = starryfish::mac::FixtureFingerprint(temporary.path / leaf);
    Rejected([&] { starryfish::mac::WriteNewExtensionStore(parent, leaf, first); }); Check(starryfish::mac::FixtureFingerprint(temporary.path / leaf) == saved);
    { leveldb::Options options; leveldb::DB* opened = nullptr; Check(leveldb::DB::Open(options, (temporary.path / leaf).string(), &opened).ok());
      std::unique_ptr<leveldb::DB> updated(opened); leveldb::WriteOptions write; write.sync = true;
      Check(updated->Put(write, "", "false").ok() && updated->Put(write, "new-value", "123").ok() && updated->Delete(write, "__proto__").ok()); }
    const auto updated = starryfish::mac::ReadClosedExtensionStore(temporary.path / leaf); auto result = Decode(updated);
    Check(CFGetTypeID((__bridge CFTypeRef)result[@""]) == CFBooleanGetTypeID() && ![result[@""] boolValue] && [result[@"new-value"] intValue] == 123 && !result[@"__proto__"]);
  }
  { starryfish::mac::PrivateDirectory parent(temporary.path); gbrowser::SensitiveBytes empty(gbrowser::BackupBytes{'{','}'});
    starryfish::mac::WriteNewExtensionStore(parent, "empty", empty); Check([Decode(starryfish::mac::ReadClosedExtensionStore(temporary.path / "empty")) count] == 0); }
  size_t bad_index = 0;
  for (const auto& bad : {std::string("[]"),std::string("null"),std::string("{\"same\":1,\"s\\u0061me\":2}"),std::string("{\"x\":{\"same\":1,\"same\":2}}"),std::string("{\"x\":\"\\ud800\"}"),std::string("{\"x\":\"\xff\"}"),std::string("{\"x\":NaN}"),std::string("{}tail")}) {
    const auto leaf = "bad-write-" + std::to_string(bad_index++); starryfish::mac::PrivateDirectory parent(temporary.path); gbrowser::SensitiveBytes data(gbrowser::BackupBytes(bad.begin(), bad.end()));
    Rejected([&] { starryfish::mac::WriteNewExtensionStore(parent, leaf, data); }); Check(!fs::exists(temporary.path / leaf));
  }
  for (const auto size : {size_t(0), gbrowser::kBackupPayloadLimit + 1}) {
    starryfish::mac::PrivateDirectory parent(temporary.path); gbrowser::SensitiveBytes data(gbrowser::BackupBytes(size, ' '));
    Rejected([&] { starryfish::mac::WriteNewExtensionStore(parent, "bad-size", data); }); Check(!fs::exists(temporary.path / "bad-size"));
  }
  std::map<std::string, std::string> large;
  for (int i = 0; i < 1000; ++i) large.emplace("value-" + std::to_string(i), '"' + std::string(2048, 'x') + '"');
  const auto compressed = temporary.path / "compressed"; Create(compressed, large, true).reset();
  size_t stored = 0; for (const auto& [_, bytes] : Files(compressed)) stored += bytes.size(); Check(stored < 512 * 1024);
  Check([Decode(starryfish::mac::ReadClosedExtensionStore(compressed)) isEqual:Expected(large)]);
  for (const auto& bad : {std::string("{\"same\":1,\"same\":2}"), std::string("not-json"), std::string("\"\xff\"", 3)}) {
    const auto path = temporary.path / ("bad-" + std::to_string(bad.size())); Create(path, {{"invalid", bad}}, false).reset();
    const auto original = Files(path); Rejected([&] { (void)starryfish::mac::ReadClosedExtensionStore(path); }); Check(Files(path) == original);
  }
  const auto source = temporary.path / "log";
  fs::create_symlink(source, temporary.path / "linked"); Rejected([&] { (void)starryfish::mac::ReadClosedExtensionStore(temporary.path / "linked"); });
  fs::create_hard_link(source / "CURRENT", temporary.path / "hard"); Rejected([&] { (void)starryfish::mac::ReadClosedExtensionStore(source); }); fs::remove(temporary.path / "hard");
  chmod((source / "CURRENT").c_str(), 0644); Rejected([&] { (void)starryfish::mac::ReadClosedExtensionStore(source); }); chmod((source / "CURRENT").c_str(), 0600);
  { std::ofstream extra(source / "unrelated"); extra << "preserve"; }
  Rejected([&] { (void)starryfish::mac::ReadClosedExtensionStore(source); }); Check(Files(source).at("unrelated") == "preserve");
  const auto corrupt = temporary.path / "corrupt"; Create(corrupt, values, true).reset();
  for (const auto& entry : fs::directory_iterator(corrupt)) if (entry.path().extension() == ".ldb") {
    std::fstream file(entry.path(), std::ios::in | std::ios::out | std::ios::binary); char byte; file.read(&byte, 1); byte ^= 1; file.seekp(0); file.write(&byte, 1);
  }
  const auto damaged = Files(corrupt); Rejected([&] { (void)starryfish::mac::ReadClosedExtensionStore(corrupt); }); Check(Files(corrupt) == damaged);
  const auto oversized = temporary.path / "oversized"; Create(oversized, {{"large", '"' + std::string(gbrowser::kBackupPayloadLimit, 'x') + '"'}}, true).reset();
  Rejected([&] { (void)starryfish::mac::ReadClosedExtensionStore(oversized); });
  const auto budget = temporary.path / "budget"; Create(budget, values, false).reset();
  const auto huge = budget / "999999.log"; { std::ofstream file(huge); }
  Check(!truncate(huge.c_str(), 64*1024*1024+1)); Rejected([&] { (void)starryfish::mac::ReadClosedExtensionStore(budget); });
  Check(fs::file_size(huge) == 64*1024*1024+1);
  std::cout << "PASS closed extension logical reads/reconstruction, exact JSON tokens/UTF-8 keys, updates, no overwrite, lock exclusion, corruption and file boundaries; source preserved\n";
  return 0;
} catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; } } }
