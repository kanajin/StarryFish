#include "closed_local_storage.h"
#include "closed_leveldb.h"
#include "fixture_fingerprint.h"
#include "leveldb/db.h"
#include "leveldb/write_batch.h"
#include <algorithm>
#include <fcntl.h>
#include <iostream>
#include <map>
#include <source_location>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace starryfish::mac;
namespace {
void Check(bool value, const std::source_location where = std::source_location::current()) {
  if (!value) throw std::runtime_error("synthetic local storage check failed at " + std::to_string(where.line()));
}
template<class F> void Rejected(F operation) { bool failed = false; try { operation(); } catch (const std::exception&) { failed = true; } Check(failed); }
struct Temporary {
  fs::path path;
  Temporary() { char name[] = "/private/tmp/sf-closed-local-XXXXXX"; auto p = mkdtemp(name); Check(p); path = p; }
  ~Temporary() { fs::remove_all(path); } // Only this test's freshly created fixture.
};
std::string U16(const std::u16string& text) {
  std::string bytes;
  for (const auto c : text) { bytes += char(c & 255); bytes += char(c >> 8); }
  return bytes;
}
std::string Encoded(const std::u16string& text) { return std::string(1, '\0') + U16(text); }
std::string Latin1(const std::string& text) { return std::string(1, '\1') + text; }
std::string Key(const std::string& area, const std::string& name) { return '_' + area + '\0' + name; }
using Rows = std::map<std::string, std::string>;
Rows Basic() { return {{"VERSION", "1"}, {"META:https://a.test", std::string("\x08\x01\x10\x01", 4)}}; }
std::unique_ptr<leveldb::DB> Create(const fs::path& path, const Rows& rows, bool compact) {
  leveldb::Options options; options.create_if_missing = true; options.compression = leveldb::kSnappyCompression;
  leveldb::DB* opened = nullptr; Check(leveldb::DB::Open(options, path.string(), &opened).ok());
  std::unique_ptr<leveldb::DB> db(opened); leveldb::WriteBatch batch;
  for (const auto& [key, value] : rows) batch.Put(key, value);
  const auto deleted = Key("https://a.test", Latin1("deleted")); batch.Put(deleted, Latin1("gone")); batch.Delete(deleted);
  leveldb::WriteOptions write; write.sync = true; Check(db->Write(write, &batch).ok());
  if (compact) db->CompactRange(nullptr, nullptr);
  return db;
}
bool Equal(const gbrowser::SensitiveBytes& actual, const std::u16string& expected) {
  const auto bytes = U16(expected); return actual.bytes() == gbrowser::BackupBytes(bytes.begin(), bytes.end());
}
bool Has(const ClosedLocalStorageArea& area, const std::u16string& key, const std::u16string& value) {
  return std::any_of(area.items.begin(), area.items.end(), [&](const auto& item) { return Equal(item.key_utf16le, key) && Equal(item.value_utf16le, value); });
}
gbrowser::SensitiveBytes Data(const std::string& value) { return gbrowser::SensitiveBytes(gbrowser::BackupBytes(value.begin(), value.end())); }
void Actual(int argc, char** argv) {
  Check(argc == 4 || argc == 5); const fs::path root(argv[1]); PrivateDirectory directory(root);
  constexpr char marker[] = "StarryFish synthetic P0 mock-keychain v2";
  Check(directory.Read("starryfish-p0-synthetic") == std::string(marker, sizeof(marker)));
  const auto port = std::string(argv[2]); Check(!port.empty() && port.size() <= 5 && port.find_first_not_of("0123456789") == port.npos && std::stoi(port) >= 1024 && std::stoi(port) <= 65535);
  const auto path = root / "Default/Local Storage/leveldb";
  if (argc == 5 && std::string(argv[3]) == "rebuild") {
    PrivateDirectory destination(argv[4]); Check(destination.Empty() && destination.path() != root &&
        destination.path().string().rfind(root.string() + '/', 0) != 0 && root.string().rfind(destination.path().string() + '/', 0) != 0);
    const auto before = FixtureFingerprint(path); const auto values = ReadClosedLocalStorage(path);
    const auto found = std::find_if(values.begin(), values.end(), [&](const auto& area) { return area.storage_key == "http://fixture.starryfish.invalid:" + port; });
    const auto expected = std::u16string(u"synthetic-script-setting:中文🍀\n\0end", sizeof(u"synthetic-script-setting:中文🍀\n\0end") / sizeof(char16_t) - 1);
    Check(found != values.end() && found->items.size() == 1 && Has(*found, u"__starryfishScriptFixture", expected));
    size_t populated = 0; for (const auto& area : values) populated += !area.items.empty();
    destination.CreateFile("starryfish-p0-synthetic", std::string(marker, sizeof(marker))); destination.CreateChild("Default");
    PrivateDirectory browser(destination.path() / "Default"); Check(!mkdirat(browser.fd(), "Local Storage", 0700) && !fsync(browser.fd()));
    PrivateDirectory local(browser.path() / "Local Storage"); WriteNewLocalStorage(local, "leveldb", values);
    destination.CreateFile("local-storage-restored", "StarryFish synthetic logical storage restore v1\n");
    Check(FixtureFingerprint(path) == before && !fs::equivalent(path / "CURRENT", local.path() / "leveldb/CURRENT"));
    std::cout << "RESTORE areas=" << values.size() << "\nRESTORE empty_areas=" << values.size() - populated << "\nPASS logical local storage rebuilt into independent synthetic DB; source unchanged\n"; return;
  }
  if (argc == 5) {
    Check(std::string(argv[3]) == "busy");
    const int fd = open((path / "LOCK").c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC); Check(fd >= 0);
    struct flock lock{}; lock.l_type = F_WRLCK; lock.l_whence = SEEK_SET;
    const bool owned = !fcntl(fd, F_GETLK, &lock) && lock.l_type == F_WRLCK && lock.l_pid > 1 && getpgid(lock.l_pid) == std::stoi(argv[4]);
    close(fd); Check(owned); Rejected([&] { (void)ReadClosedLocalStorage(path); });
    std::cout << "PASS live Chromium local storage lock owner and reader exclusion\n"; return;
  }
  Check(std::string(argv[3]) == "closed"); const auto before = FixtureFingerprint(path);
  const auto areas = ReadClosedLocalStorage(path); const auto origin = "http://fixture.starryfish.invalid:" + port;
  const auto found = std::find_if(areas.begin(), areas.end(), [&](const auto& area) { return area.storage_key == origin; });
  const auto value = std::u16string(u"synthetic-script-setting:中文🍀\n\0end", sizeof(u"synthetic-script-setting:中文🍀\n\0end") / sizeof(char16_t) - 1);
  Check(found != areas.end() && found->items.size() == 1 && Has(*found, u"__starryfishScriptFixture", value));
  Check(FixtureFingerprint(path) == before);
  std::cout << "PASS actual Chromium local storage logical values and unchanged source\n";
}
}
int main(int argc, char** argv) { try {
  umask(0077);
  if (argc != 1) { Actual(argc, argv); return 0; }
  Temporary temporary; auto rows = Basic();
  rows.emplace("METAACCESS:https://a.test", std::string("\x08\x01", 2));
  rows.emplace("METAACCESS:https://empty.test", std::string("\x08\x01", 2));
  const auto partition = "https://a.test/^0https://top.test";
  rows.emplace("META:" + std::string(partition), std::string("\x08\x01\x10\x01", 4));
  rows.emplace(Key("https://a.test", Latin1("")), Latin1(""));
  rows.emplace(Key("https://a.test", Latin1(std::string("a\0\xe9", 3))), Latin1(std::string("\0\xff", 2)));
  rows.emplace(Key("https://a.test", Encoded(u"中文🍀")), Encoded(u"\ufeff\ufeffe\u0301"));
  const std::u16string lone{char16_t(0xd800), u'x', char16_t(0xdc00)};
  rows.emplace(Key("https://a.test", Encoded(lone)), Encoded(lone));
  rows.emplace(Key(partition, Latin1("")), Latin1("partitioned"));
  for (bool compact : {false, true}) {
    const auto path = temporary.path / (compact ? "table" : "wal"); auto db = Create(path, rows, compact);
    const auto child = fork(); Check(child >= 0);
    if (!child) { try { Rejected([&] { (void)ReadClosedLocalStorage(path); }); _exit(0); } catch (...) { _exit(1); } }
    int status = 0; Check(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0); db.reset();
    const auto before = FixtureFingerprint(path); const auto areas = ReadClosedLocalStorage(path);
    Check(areas.size() == 3 && areas[0].storage_key == "https://a.test" && areas[0].items.size() == 4);
    Check(Has(areas[0], u"", u"") && Has(areas[0], std::u16string(u"a\0é", 3), std::u16string(u"\0ÿ", 2)) && Has(areas[0], u"中文🍀", u"\ufeff\ufeffe\u0301") && Has(areas[0], lone, lone));
    Check(areas[1].storage_key == partition && Has(areas[1], u"", u"partitioned") && areas[2].storage_key == "https://empty.test" && areas[2].items.empty());
    Check(FixtureFingerprint(path) == before); (void)ReadClosedLocalStorage(path); Check(FixtureFingerprint(path) == before);
    const std::string leaf = compact ? "rebuilt-table" : "rebuilt-wal"; PrivateDirectory parent(temporary.path);
    WriteNewLocalStorage(parent, leaf, areas); const auto rebuilt = ReadClosedLocalStorage(temporary.path / leaf);
    Check(rebuilt.size() == 3 && Has(rebuilt[0], lone, lone) && Has(rebuilt[1], u"", u"partitioned") && rebuilt[2].items.empty());
    Check(!fs::equivalent(path / "CURRENT", temporary.path / leaf / "CURRENT") && FixtureFingerprint(path) == before);
    const auto saved = FixtureFingerprint(temporary.path / leaf); Rejected([&] { WriteNewLocalStorage(parent, leaf, areas); }); Check(FixtureFingerprint(temporary.path / leaf) == saved);
    { leveldb::Options options; leveldb::DB* opened = nullptr; Check(leveldb::DB::Open(options, (temporary.path / leaf).string(), &opened).ok());
      std::unique_ptr<leveldb::DB> updated(opened); leveldb::WriteOptions write; write.sync = true;
      Check(updated->Put(write, Key("https://a.test", Latin1("")), Latin1("updated by browser encoding")).ok()); }
    const auto updated = ReadClosedLocalStorage(temporary.path / leaf);
    Check(updated[0].items.size() == 4 && Has(updated[0], u"", u"updated by browser encoding") && Has(updated[0], lone, lone));
  }
  { PrivateDirectory parent(temporary.path); std::vector<ClosedLocalStorageArea> empty; WriteNewLocalStorage(parent, "empty", empty); Check(ReadClosedLocalStorage(temporary.path / "empty").empty()); }
  for (int kind = 0; kind < 6; ++kind) {
    std::vector<ClosedLocalStorageArea> values; values.push_back({"https://a.test", {}}); values[0].items.push_back({Data(U16(u"key")), Data(U16(u"value"))});
    if (kind == 0) values[0].items[0].key_utf16le = Data("odd");
    if (kind == 1) values[0].items[0].value_utf16le = Data("odd");
    if (kind == 2) values.push_back({"https://a.test", {}});
    if (kind == 3) values[0].items.push_back({Data(U16(u"key")), Data(U16(u"duplicate"))});
    if (kind == 4) values[0].storage_key = "bad\narea";
    if (kind == 5) values[0].items[0].value_utf16le = Data(std::string(gbrowser::kBackupPayloadLimit + 2, '\0'));
    const auto leaf = "bad-write-" + std::to_string(kind); PrivateDirectory parent(temporary.path);
    Rejected([&] { WriteNewLocalStorage(parent, leaf, values); }); Check(!fs::exists(temporary.path / leaf));
  }
  { PrivateDirectory parent(temporary.path); std::vector<ClosedLevelDbRow> values; values.push_back({Data("key"), Data("value")});
    for (const std::string leaf : {"../escape", "has space"}) Rejected([&] { WriteNewClosedLevelDb(parent, leaf, values); });
    fs::create_symlink(temporary.path / "wal", temporary.path / "linked-destination"); Rejected([&] { WriteNewClosedLevelDb(parent, "linked-destination", values); });
    bool unknown = false; try { WriteNewClosedLevelDb(parent, "interrupted", values, [] { throw std::runtime_error("synthetic failure"); }); } catch (const StorageFailure& e) { unknown = e.outcome == WriteOutcome::Unknown; }
    Check(unknown && fs::exists(temporary.path / "interrupted/LOCK")); const auto evidence = FixtureFingerprint(temporary.path / "interrupted");
    Rejected([&] { WriteNewClosedLevelDb(parent, "interrupted", values); }); Check(FixtureFingerprint(temporary.path / "interrupted") == evidence);
    const auto child = fork(); Check(child >= 0); if (!child) { WriteNewClosedLevelDb(parent, "process-interrupted", values, [] { _exit(89); }); _exit(90); }
    int status = 0; Check(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 89 && fs::exists(temporary.path / "process-interrupted/LOCK"));
    const auto persisted = FixtureFingerprint(temporary.path / "process-interrupted"); Rejected([&] { WriteNewClosedLevelDb(parent, "process-interrupted", values); }); Check(FixtureFingerprint(temporary.path / "process-interrupted") == persisted);
  }
  for (int kind = 0; kind < 13; ++kind) {
    auto bad = Basic(); bad.emplace(Key("https://a.test", Latin1("key")), Latin1("value"));
    if (kind == 0) bad["VERSION"] = "2";
    if (kind == 1) bad.erase("VERSION");
    if (kind == 2) bad.emplace("unknown", "retain");
    if (kind == 3) bad["META:https://a.test"] = std::string("\x08\x80", 2);
    if (kind == 4) bad["META:https://a.test"] = std::string("\x08\x01\x08\x01\x10\x01", 6);
    if (kind == 5) bad["META:https://a.test"] += std::string("\x18\x01", 2);
    if (kind == 6) bad.emplace(Key("", Latin1("bad")), Latin1("retain"));
    if (kind == 7) bad.emplace(Key("bad\narea", Latin1("bad")), Latin1("retain"));
    if (kind == 8) bad.erase("META:https://a.test");
    if (kind == 9) bad.emplace(Key("https://a.test", std::string("\2bad", 4)), Latin1("retain"));
    if (kind == 10) bad[Key("https://a.test", Latin1("key"))] = std::string("\0x", 2);
    if (kind == 11) bad.emplace(Key("https://a.test", Encoded(u"key")), Latin1("ambiguous"));
    if (kind == 12) bad[Key("https://a.test", Latin1("key"))] = Latin1(std::string(9 * 1024 * 1024, 'x'));
    const auto path = temporary.path / ("bad-" + std::to_string(kind)); Create(path, bad, true).reset();
    const auto before = FixtureFingerprint(path); Rejected([&] { (void)ReadClosedLocalStorage(path); }); Check(FixtureFingerprint(path) == before);
  }
  std::cout << "PASS closed local storage WAL/table reads and logical reconstruction, partition identity, exact UTF-16/NUL/surrogates, lock exclusion, no overwrite and retained process-failure evidence\n";
  return 0;
} catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; } }
