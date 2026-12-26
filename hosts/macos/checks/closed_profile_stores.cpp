#include "closed_profile_stores.h"
#include "closed_extension_store.h"
#include "closed_local_storage.h"
#include "fixture_fingerprint.h"
#include "leveldb/db.h"
#include <sqlite3.h>
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <source_location>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace starryfish::mac;
namespace {
std::string executable;
void Check(bool value, const std::source_location where = std::source_location::current()) {
  if (!value) throw std::runtime_error("synthetic closed profile check failed at " + std::to_string(where.line()));
}
template<class F> void Rejected(F action) { bool rejected = false; try { action(); } catch (const StorageFailure&) { rejected = true; } Check(rejected); }
template<class F> void Child(F action) {
  const auto pid = fork(); Check(pid >= 0);
  if (!pid) { try { action(); _exit(0); } catch (const std::exception& error) { std::cerr << "synthetic closed profile child: " << error.what() << '\n'; _exit(1); } catch (...) { _exit(1); } }
  int status = 0; pid_t waited; do { waited = waitpid(pid,&status,0); } while (waited < 0 && errno == EINTR);
  if (waited != pid || !WIFEXITED(status) || WEXITSTATUS(status)) std::cerr << "synthetic closed profile child status=" << status << " wait_failed=" << (waited != pid) << '\n';
  Check(waited == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
void RecordLock(const fs::path& path, bool available) {
  const int fd = open((path / "LOCK").c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC); Check(fd >= 0);
  struct flock lock{}; lock.l_type = F_WRLCK; lock.l_whence = SEEK_SET;
  const bool locked = !fcntl(fd, F_SETLK, &lock); close(fd); Check(locked == available);
}
struct Fixture {
  fs::path root, browser;
  Profile profile;
  Fixture() {
    char name[] = "/private/tmp/sf-closed-profile-XXXXXX"; auto path = mkdtemp(name); Check(path); root = path;
    ProfileStore store(root); profile = store.profiles().front(); browser = store.OpenProfile(profile.id)->path() / "Browser";
    PrivateDirectory(browser).CreateChild("Default");
    for (const std::string name : {"a", "b"}) {
      leveldb::Options options; options.create_if_missing = true; leveldb::DB* opened = nullptr;
      Check(leveldb::DB::Open(options, (browser / "Default" / name).string(), &opened).ok());
      std::unique_ptr<leveldb::DB> database(opened); leveldb::WriteOptions write; write.sync = true;
      Check(database->Put(write, "entry", "{\"value\":\"" + name + "\"}").ok());
    }
    PrivateDirectory(browser / "Default").CreateFile("native-profile-fixture","StarryFish synthetic closed profile SQLite fixture v1\n");
    const auto path_text = (browser / "Default").string();
    Child([&] { execl(executable.c_str(),executable.c_str(),"--fixture-create-sqlite",path_text.c_str(),static_cast<char*>(nullptr)); _exit(1); });
  }
  ~Fixture() { fs::remove_all(root); } // Only this freshly generated fixture.
};
const std::vector<fs::path> paths{"Default/a", "Default/b"};
void Actual(int argc, char** argv) {
  Check(argc == 3 || argc == 4); const fs::path root(argv[1]); PrivateDirectory parent(root.parent_path());
  Check(root.filename() == "application" && parent.Read("cleanup-fixture") == "StarryFish synthetic cleanup v1\n" && parent.Read("neighbor") == "synthetic neighbor\n");
  if (argc == 4) {
    Check(std::string(argv[2]) == "busy"); const int fd = open((root / "catalogue.lock").c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC); Check(fd >= 0);
    const auto pid = std::stoi(argv[3]); Check(pid > 1 && getpgid(pid) == pid && !kill(pid, 0));
    const auto acquired = flock(fd, LOCK_EX | LOCK_NB); const bool busy = acquired != 0 && (errno == EWOULDBLOCK || errno == EAGAIN);
    if (!acquired) flock(fd, LOCK_UN); close(fd); Check(busy);
    Rejected([&] { ProfileStore::OpenExistingReadOnly(root); }); std::cout << "PASS live CEF catalogue busy and read-only capture refused\n"; return;
  }
  Check(std::string(argv[2]) == "closed"); const auto before = FixtureFingerprint(root); Profile expected; fs::path browser;
  { auto catalogue = ProfileStore::OpenExistingReadOnly(root); catalogue->CheckReadOnly();
    const auto found = std::find_if(catalogue->profiles().begin(), catalogue->profiles().end(), [&](const auto& value) { return value.id == catalogue->selected(); });
    Check(found != catalogue->profiles().end()); expected = *found; browser = catalogue->OpenProfile(expected.id)->path() / "Browser"; }
  std::vector<fs::path> stores{"Default/Local Storage/leveldb"}; PrivateDirectory extensions(browser / "Default/Local Extension Settings");
  for (const auto& id : extensions.Entries(64)) { Check(id.size() == 32 && id.find_first_not_of("abcdefghijklmnop") == id.npos); stores.push_back(fs::path("Default/Local Extension Settings") / id); }
  Check(stores.size() >= 2);
  { ClosedProfileStores group(root, expected, stores, {"Default/Cookies"}); const auto local = ReadClosedLocalStorage(group.store(0)); Check(!local.empty());
    for (size_t i = 1; i < group.size(); ++i) { const auto values = ReadClosedExtensionStore(group.store(i)); Check(values.bytes().size() >= 2); }
    size_t rows = 0; Check(group.sqlite_size() == 1);
    group.sqlite_store(0).Read("SELECT name FROM sqlite_schema WHERE type='table' AND name='cookies'", [&](const auto& row) { Check(++rows == 1 && row.size() == 1 && row[0].type == ClosedSqliteCell::Type::Text && row[0].bytes == "cookies"); }); Check(rows == 1);
    group.Check(); Child([&] { Rejected([&] { ProfileStore active(root); }); for (const auto& path : stores) RecordLock(browser / path, false);
      const int fd = open((browser / "Default/Cookies").c_str(), O_RDWR | O_CLOEXEC); Check(fd >= 0); struct flock lock{}; lock.l_type = F_WRLCK; lock.l_whence = SEEK_SET; Check(fcntl(fd, F_SETLK, &lock) != 0); close(fd); });
    std::cout << "COHORT stores=" << group.size() << " sqlite=" << group.sqlite_size() << '\n'; }
  Check(FixtureFingerprint(root) == before); std::cout << "PASS closed CEF catalogue/cohort exclusion and unchanged profile tree\n";
}
}
int main(int argc, char** argv) { try {
  umask(0077); executable = fs::canonical(argv[0]).string();
  if (argc == 3 && std::string(argv[1]) == "--fixture-create-sqlite") {
    PrivateDirectory root(argv[2]); Check(root.Read("native-profile-fixture") == "StarryFish synthetic closed profile SQLite fixture v1\n");
    sqlite3* db = nullptr; Check(sqlite3_open((root.path() / "Cookies").c_str(),&db) == SQLITE_OK);
    Check(sqlite3_exec(db,"CREATE TABLE entries(id INTEGER); INSERT INTO entries VALUES(7)",nullptr,nullptr,nullptr) == SQLITE_OK && sqlite3_close(db) == SQLITE_OK); return 0;
  }
  if (argc != 1) { Actual(argc, argv); return 0; }
  { Fixture fixture; const auto before = FixtureFingerprint(fixture.root);
    { ClosedProfileStores group(fixture.root, fixture.profile, paths, {"Default/Cookies"});
      Check(group.profile().id == fixture.profile.id && group.size() == 2 && group.sqlite_size() == 1);
      auto first = ReadClosedExtensionStore(group.store(0)); Check(!first.bytes().empty());
      size_t count = 0; group.sqlite_store(0).Read("SELECT id FROM entries", [&](const auto& row) { Check(++count == 1 && row.size() == 1 && row[0].integer == 7); }); Check(count == 1);
      Child([&] { for (const auto& path : paths) RecordLock(fixture.browser / path, false); Rejected([&] { ProfileStore writer(fixture.root); }); Rejected([&] { group.Check(); }); });
      // A duplicate path wrapper must not open/close another LOCK fd.
      Rejected([&] { ReadClosedExtensionStore(fixture.browser / paths[0]); });
      Rejected([&] { ClosedSqlite duplicate(fixture.browser / "Default/Cookies"); });
      Rejected([&] { ClosedSqlite wrong_type(fixture.browser / paths[0] / "LOCK"); });
      Child([&] { for (const auto& path : paths) RecordLock(fixture.browser / path, false); });
      auto second = ReadClosedExtensionStore(group.store(1)); Check(!second.bytes().empty()); group.Check();
    }
    Check(FixtureFingerprint(fixture.root) == before); Child([&] { for (const auto& path : paths) RecordLock(fixture.browser / path, true); });
    auto readonly = ProfileStore::OpenExistingReadOnly(fixture.root); readonly->CheckReadOnly();
    Rejected([&] { readonly->CreatePrepared("blocked", [](gbrowser::NewProfileStage&) {}, [](const gbrowser::NewProfileStage&) { return true; }); });
    Check(!fs::exists(fixture.root / "PendingProfiles"));
  }
  for (int kind = 0; kind < 5; ++kind) {
    Fixture fixture; auto invalid = paths;
    if (kind == 0) invalid = {paths[0], paths[0]};
    if (kind == 1) invalid = {"../outside"};
    if (kind == 2) invalid = {fixture.browser / paths[0]};
    if (kind == 3) invalid = {"Default/../outside"};
    if (kind == 4) invalid = {};
    const auto before = FixtureFingerprint(fixture.root); Rejected([&] { ClosedProfileStores group(fixture.root, fixture.profile, invalid); }); Check(FixtureFingerprint(fixture.root) == before);
  }
  { Fixture fixture; auto wrong = fixture.profile; wrong.name = "wrong"; Rejected([&] { ClosedProfileStores group(fixture.root, wrong, paths); }); }
  { Fixture fixture; Rejected([&] { ClosedProfileStores group(fixture.root, fixture.profile, paths, {paths[0]}); });
    Rejected([&] { ClosedProfileStores group(fixture.root, fixture.profile, paths, {"Default/../Cookies"}); });
    Rejected([&] { ClosedProfileStores group(fixture.root, fixture.profile, paths, {"Default/a/LOCK"}); }); }
  { Fixture fixture; const auto embedded = fixture.browser / "Default/a/LOG";
    fs::copy_file(fixture.browser / "Default/Cookies", embedded, fs::copy_options::overwrite_existing); const auto before = FixtureFingerprint(fixture.root);
    { ClosedSqlite sqlite(embedded); ClosedLevelDb level(fixture.browser / paths[0]);
      Rejected([&] { level.Read([](auto, auto) {}); }); sqlite.Verify();
      Child([&] { const int fd = open(embedded.c_str(), O_RDWR | O_CLOEXEC); Check(fd >= 0); struct flock lock{}; lock.l_type = F_WRLCK; lock.l_whence = SEEK_SET; Check(fcntl(fd, F_SETLK, &lock) != 0); close(fd); RecordLock(fixture.browser / paths[0], false); });
    } Check(FixtureFingerprint(fixture.root) == before);
  }
  { Fixture fixture; ClosedProfileStores group(fixture.root, fixture.profile, paths, {"Default/Cookies"});
    Rejected([&] { group.sqlite_store(0).Read("DELETE FROM entries", [](const auto&) {}); }); Rejected([&] { group.store(0); }); }
  { Fixture fixture; const auto before = FixtureFingerprint(fixture.root);
    { ClosedProfileStores group(fixture.root, fixture.profile, paths); Rejected([&] { group.store(0).Read([](auto, auto) { throw StorageFailure(); }); }); Rejected([&] { group.Check(); }); }
    Check(FixtureFingerprint(fixture.root) == before);
  }
  { Fixture fixture; ClosedProfileStores group(fixture.root, fixture.profile, paths); (void)ReadClosedExtensionStore(group.store(0));
    PrivateDirectory(fixture.browser / paths[0]).CreateFile("foreign", "retained"); Rejected([&] { group.Check(); }); Rejected([&] { group.store(1); }); Check(fs::exists(fixture.browser / paths[0] / "foreign"));
  }
  { Fixture fixture; ClosedProfileStores group(fixture.root, fixture.profile, paths); (void)ReadClosedExtensionStore(group.store(0));
    { std::ofstream changed(fixture.root / "profiles.state", std::ios::app); changed << "unexpected"; }
    Rejected([&] { group.Check(); });
  }
  { Fixture fixture; ClosedProfileStores group(fixture.root, fixture.profile, paths);
    { std::ofstream changed(fixture.root / "catalogue.lock", std::ios::app); changed << "unexpected"; }
    Rejected([&] { group.Check(); });
  }
  for (bool sqlite : {false, true}) { Fixture fixture; int ready[2], release[2]; Check(!pipe(ready) && !pipe(release)); const auto pid = fork(); Check(pid >= 0);
    const auto busy = sqlite ? fixture.browser / "Default/Cookies" : fixture.browser / paths[1] / "LOCK";
    if (!pid) { close(ready[0]); close(release[1]); const int fd = open(busy.c_str(), O_RDWR | O_CLOEXEC); struct flock lock{}; lock.l_type = F_WRLCK; lock.l_whence = SEEK_SET; if (fd < 0 || fcntl(fd, F_SETLK, &lock)) _exit(1); char byte = 1; if (write(ready[1], &byte, 1) != 1 || read(release[0], &byte, 1) != 1) _exit(1); close(fd); _exit(0); }
    close(ready[1]); close(release[0]); char byte; Check(read(ready[0], &byte, 1) == 1);
    bool rejected = false; try { ClosedProfileStores group(fixture.root, fixture.profile, paths, {"Default/Cookies"}); } catch (const StorageFailure&) { rejected = true; }
    Check(write(release[1], "x", 1) == 1); close(ready[0]); close(release[1]); int status = 0; Check(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0 && rejected);
    Child([&] { for (const auto& path : paths) RecordLock(fixture.browser / path, true); }); ClosedProfileStores retried(fixture.root, fixture.profile, paths, {"Default/Cookies"}); retried.Check();
  }
  std::cout << "PASS closed profile catalogue and retained LevelDB/SQLite cohorts, duplicates, partial acquisition, mutation and process ownership\n"; return 0;
} catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; } }
