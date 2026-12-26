#include "closed_sqlite.h"
#include "fixture_fingerprint.h"
#include <sqlite3.h>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <source_location>
#include <signal.h>
#include <sys/wait.h>

namespace fs = std::filesystem;
using namespace starryfish::mac;
namespace {
std::string executable;
constexpr char kFixtureMarker[] = "StarryFish synthetic native SQLite fixture v1\n";
void Check(bool value, const std::source_location where = std::source_location::current()) {
  if (!value) throw std::runtime_error("synthetic SQLite check failed at " + std::to_string(where.line()));
}
template<class F> void Rejected(F action) { bool rejected = false; try { action(); } catch (const StorageFailure&) { rejected = true; } Check(rejected); }
template<class F> void Child(F action, const std::source_location where = std::source_location::current()) {
  const auto pid = fork(); Check(pid >= 0);
  if (!pid) { try { action(); _exit(0); } catch (const std::exception& error) { std::cerr << "synthetic SQLite child at " << where.line() << ": " << error.what() << '\n'; _exit(1); } catch (...) { _exit(1); } }
  int status = 0; pid_t waited; do { waited = waitpid(pid,&status,0); } while (waited < 0 && errno == EINTR);
  if (waited != pid || !WIFEXITED(status) || WEXITSTATUS(status)) std::cerr << "synthetic SQLite child at " << where.line() << " status=" << status << " wait_failed=" << (waited != pid) << '\n';
  Check(waited == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
void Exec(sqlite3* db, const char* sql) { Check(sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK); }
struct Fixture {
  fs::path root, database;
  explicit Fixture(bool wal) {
    char name[] = "/private/tmp/sf-closed-sqlite-XXXXXX"; const auto path = mkdtemp(name); Check(path); root = path; database = root / "Cookies";
    PrivateDirectory(root).CreateFile("sqlite-fixture",kFixtureMarker);
    const auto directory = root.string();
    Child([&] { execl(executable.c_str(),executable.c_str(),"--fixture-create",directory.c_str(),wal ? "wal" : "delete",nullptr); _exit(3); });
  }
  void Change(const char* sql, bool crash) {
    const auto directory = root.string();
    Child([&] { execl(executable.c_str(),executable.c_str(),crash ? "--fixture-sql-crash" : "--fixture-sql",directory.c_str(),sql,nullptr); _exit(3); });
  }
  ~Fixture() { fs::remove_all(root); } // Only this freshly generated fixture.
};
pid_t StartWorker(const Fixture& fixture, const char* mode, int (&ready)[2], int (&command)[2]) {
  const auto directory = fixture.root.string(), output = std::to_string(ready[1]), input = std::to_string(command[0]);
  const auto pid = fork(); Check(pid >= 0);
  if (!pid) {
    close(ready[0]); close(command[1]);
    execl(executable.c_str(),executable.c_str(),mode,directory.c_str(),output.c_str(),input.c_str(),nullptr); _exit(3);
  }
  return pid;
}
void RecordLock(const fs::path& path, bool available) {
  const int fd = open(path.c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC); Check(fd >= 0);
  struct flock lock{}; lock.l_type = F_WRLCK; lock.l_whence = SEEK_SET; const bool locked = !fcntl(fd, F_SETLK, &lock); close(fd); Check(locked == available);
}
void Read(const ClosedSqlite& db) {
  size_t count = 0;
  db.Read("SELECT id,text_value,blob_value,real_value,null_value FROM entries ORDER BY id", [&](const auto& row) {
    Check(++count == 1 && row.size() == 5);
    Check(row[0].type == ClosedSqliteCell::Type::Integer && row[0].integer == INT64_MAX);
    Check(row[1].type == ClosedSqliteCell::Type::Text && row[1].bytes == std::string_view("a\0b\xf0\x9f\x90\xa0", 7));
    Check(row[2].type == ClosedSqliteCell::Type::Blob && row[2].bytes == std::string_view("\0a\xff", 3));
    Check(row[3].type == ClosedSqliteCell::Type::Real && row[3].real == 1.25 && row[4].type == ClosedSqliteCell::Type::Null);
  }); Check(count == 1); db.Verify();
}
void Actual(int argc, char** argv) {
  Check(argc == 3 || argc == 4); const fs::path root(argv[1]); PrivateDirectory directory(root);
  constexpr char marker[] = "StarryFish synthetic P0 mock-keychain v2";
  Check(directory.Read("starryfish-p0-synthetic") == std::string(marker, sizeof(marker)));
  const auto path = root / "Default/Cookies";
  if (argc == 4) {
    Check(std::string(argv[2]) == "observe"); const auto pid = std::stoi(argv[3]); Check(pid > 1 && getpgid(pid) == pid && !kill(pid, 0));
    bool observed = false;
    for (const auto& suffix : {"", "-shm"}) {
      const int fd = open((path.string() + suffix).c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC); if (fd < 0) continue;
      struct flock lock{}; lock.l_type = F_WRLCK; lock.l_whence = SEEK_SET;
      const int result = fcntl(fd, F_GETLK, &lock); close(fd); Check(!result);
      observed = observed || lock.l_type != F_UNLCK;
    }
    // Observation only: NORMAL-mode idle connections hold no persistent lock.
    // Never try to open/capture the live CEF database in this mode.
    Check(!kill(pid, 0)); std::cout << "SQLITE posix_lock_observed=" << observed << '\n'; return;
  }
  Check(std::string(argv[2]) == "closed"); std::map<std::string,std::string> before_entries,after_entries;
  const auto before = FixtureFingerprint(root,&before_entries); size_t rows = 0; bool persistent = false, session = false;
  { ClosedSqlite db(path); db.Read("SELECT host_key,name,value,encrypted_value,is_persistent FROM cookies ORDER BY host_key,name", [&](const auto& row) {
      Check(++rows <= 2 && row.size() == 5 && row[0].type == ClosedSqliteCell::Type::Text && row[0].bytes == "fixture.starryfish.invalid" &&
          row[1].type == ClosedSqliteCell::Type::Text && row[2].type == ClosedSqliteCell::Type::Text &&
          row[3].type == ClosedSqliteCell::Type::Blob && row[4].type == ClosedSqliteCell::Type::Integer);
      const bool durable = row[1].bytes == "starryfish_p0"; const bool websocket = row[1].bytes == "ws_fixture";
      Check((durable && !persistent && row[4].integer == 1) || (websocket && !session && row[4].integer == 0));
      persistent = persistent || durable; session = session || websocket;
      // No decryption or Keychain access: synthetic cookie data must be present
      // in one of the engine's storage columns; plaintext fidelity is separate.
      Check(row[2].bytes == (durable ? "synthetic" : "synthetic-secret") || (!row[3].bytes.empty() && row[2].bytes.empty()));
    }); Check(rows == 2 && persistent && session); db.Verify(); Child([&] { RecordLock(path, false); }); }
  const auto after=FixtureFingerprint(root,&after_entries);
  if (after!=before) {
    size_t shown=0;
    for (const auto& [name,digest]:before_entries) { const auto found=after_entries.find(name); if (found==after_entries.end() || found->second!=digest) { if (shown++<16) std::cerr<<"synthetic source entry changed: "<<name<<'\n'; } }
    for (const auto& [name,_]:after_entries) if (!before_entries.count(name) && shown++<16) std::cerr<<"synthetic source entry added: "<<name<<'\n';
  }
  Check(after == before); std::cout << "PASS closed CEF Cookie rows, retained exclusion and unchanged complete synthetic tree\n";
}
}
int main(int argc, char** argv) { try {
  umask(0077); executable = fs::canonical(argv[0]).string();
  if (argc >= 3 && std::string_view(argv[1]).starts_with("--fixture-")) {
    PrivateDirectory root(argv[2]); const auto mode = std::string_view(argv[1]);
    Check(root.path().filename().string().starts_with("sf-closed-sqlite-") && root.Read("sqlite-fixture") == kFixtureMarker);
    const bool worker = mode == "--fixture-idle" || mode == "--fixture-wal-live";
    Check((worker && argc == 5) || (!worker && argc == 4 &&
        (mode == "--fixture-create" || mode == "--fixture-sql" || mode == "--fixture-sql-crash") && std::string_view(argv[3]).size() <= 65536));
    sqlite3* db = nullptr; Check(sqlite3_open((root.path() / "Cookies").c_str(),&db) == SQLITE_OK);
    if (worker) {
      const int output = std::stoi(argv[3]), input = std::stoi(argv[4]); Check(output > 2 && input > 2 && output != input);
      Exec(db, mode == "--fixture-idle" ? "PRAGMA locking_mode=NORMAL; SELECT id FROM entries" : "SELECT id FROM entries");
      char byte = 1; Check(write(output,&byte,1) == 1 && read(input,&byte,1) == 1);
      if (mode == "--fixture-idle") {
        Check(sqlite3_exec(db,"INSERT INTO entries(id) VALUES(1)",nullptr,nullptr,nullptr) == SQLITE_BUSY);
        Check(write(output,&byte,1) == 1 && read(input,&byte,1) == 1); Exec(db,"INSERT INTO entries(id) VALUES(1)");
      }
    } else if (mode == "--fixture-create") {
      const bool wal = std::string_view(argv[3]) == "wal"; Check(wal || std::string_view(argv[3]) == "delete");
      Exec(db,wal ? "PRAGMA journal_mode=WAL; PRAGMA wal_autocheckpoint=0" : "PRAGMA journal_mode=DELETE");
      Exec(db,"CREATE TABLE entries (id INTEGER PRIMARY KEY, text_value TEXT, blob_value BLOB, real_value REAL, null_value);"
          "INSERT INTO entries VALUES (9223372036854775807, CAST(x'610062f09f90a0' AS TEXT), x'0061ff', 1.25, NULL)");
      if (wal) { Exec(db,"PRAGMA cache_size=1; BEGIN; INSERT INTO entries VALUES (2,'uncommitted',zeroblob(131072),2,NULL)"); _exit(0); }
    } else { Exec(db,argv[3]); if (mode == "--fixture-sql-crash") _exit(0); }
    Check(sqlite3_close(db) == SQLITE_OK); return 0;
  }
  if (argc != 1) { Actual(argc, argv); return 0; }
  for (bool wal : {false, true}) {
    Fixture fixture(wal); const auto before = FixtureFingerprint(fixture.root);
    if (wal) Check(fs::file_size(fixture.database.string() + "-wal") > 32 && fs::exists(fixture.database.string() + "-shm"));
    { ClosedSqlite db(fixture.database); Read(db); Read(db);
      Rejected([&] { ClosedSqlite duplicate(fixture.database); });
      Child([&] { RecordLock(fixture.database, false); if (wal) { RecordLock(fixture.database.string() + "-wal", false); RecordLock(fixture.database.string() + "-shm", false); } Rejected([&] { db.Verify(); }); });
    }
    Check(FixtureFingerprint(fixture.root) == before); Child([&] { RecordLock(fixture.database, true); });
  }
  // Rebuild the heap WAL index without trusting or requiring an on-disk SHM.
  { Fixture fixture(true); fs::remove(fixture.database.string() + "-shm"); const auto before = FixtureFingerprint(fixture.root);
    { ClosedSqlite db(fixture.database); Read(db); } Check(FixtureFingerprint(fixture.root) == before); }
  { Fixture fixture(false); PrivateDirectory(fixture.root).CreateFile("Cookies-journal", ""); const auto before = FixtureFingerprint(fixture.root);
    { ClosedSqlite db(fixture.database); Read(db); Child([&] { RecordLock(fixture.database.string() + "-journal", false); }); } Check(FixtureFingerprint(fixture.root) == before); }
  { Fixture fixture(false); fixture.Change("PRAGMA journal_mode=WAL; PRAGMA wal_autocheckpoint=0; INSERT INTO entries(id,blob_value) VALUES(2,zeroblob(4194304))",true);
    const auto before = FixtureFingerprint(fixture.root); Check(fs::file_size(fixture.database.string() + "-wal") > 4194304);
    { ClosedSqlite db(fixture.database); size_t count = 0; db.Read("SELECT id FROM entries ORDER BY id", [&](const auto& row) { Check(row.size() == 1 && row[0].integer == (++count == 1 ? 2 : INT64_MAX)); }); Check(count == 2); }
    Check(FixtureFingerprint(fixture.root) == before);
  }
  for (int kind = 0; kind < 3; ++kind) {
    Fixture fixture(true); const auto wal = fixture.database.string() + "-wal";
    if (kind == 2) fs::resize_file(wal, fs::file_size(wal) - 1);
    else { std::fstream stream(wal, std::ios::binary | std::ios::in | std::ios::out); stream.seekp(kind == 0 ? 0 : 60); stream.put('x'); }
    const auto before = FixtureFingerprint(fixture.root); { ClosedSqlite db(fixture.database); Rejected([&] { Read(db); }); } Check(FixtureFingerprint(fixture.root) == before);
  }
  { Fixture fixture(false); fixture.Change("WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<65537) INSERT INTO entries(id) SELECT i FROM n",false);
    const auto before = FixtureFingerprint(fixture.root); { ClosedSqlite db(fixture.database); Rejected([&] { db.Read("SELECT null_value FROM entries", [](const auto&) {}); }); }
    Check(FixtureFingerprint(fixture.root) == before); }
  for (const std::string sql : {"DELETE FROM entries", "PRAGMA integrity_check", "ATTACH ':memory:' AS other", "SELECT id FROM entries; SELECT id FROM entries", "SELECT random()", "SELECT * FROM missing"}) {
    Fixture fixture(true); const auto before = FixtureFingerprint(fixture.root);
    { ClosedSqlite db(fixture.database); Rejected([&] { db.Read(sql, [](const auto&) {}); }); Rejected([&] { db.Verify(); }); }
    Check(FixtureFingerprint(fixture.root) == before);
  }
  { Fixture fixture(false); const auto before = FixtureFingerprint(fixture.root);
    { ClosedSqlite db(fixture.database); Rejected([&] { db.Read("SELECT id FROM entries", [](const auto&) { throw StorageFailure(); }); }); Rejected([&] { db.Verify(); }); }
    Check(FixtureFingerprint(fixture.root) == before); }
  { Fixture fixture(false); const auto before = FixtureFingerprint(fixture.root); bool inspected = false;
    { ClosedSqlite db(fixture.database); db.Read("SELECT text_value,blob_value FROM entries WHERE 0", [](const auto&) { Check(false); }, [&](const auto& names) {
        Check(names == std::vector<std::string_view>{"text_value", "blob_value"}); inspected = true;
      }); Check(inspected);
      Rejected([&] { db.Read("SELECT id FROM entries", [](const auto&) {}, [](const auto&) { throw StorageFailure(); }); }); Rejected([&] { db.Verify(); });
    } Check(FixtureFingerprint(fixture.root) == before);
  }
  for (int kind = 0; kind < 7; ++kind) {
    Fixture fixture(false);
    if (kind == 0) { fs::rename(fixture.database, fixture.root / "original"); fs::create_symlink("original", fixture.database); }
    if (kind == 1) fs::create_hard_link(fixture.database, fixture.root / "alias");
    if (kind == 2) Check(!chmod(fixture.database.c_str(), 0644));
    if (kind == 3) fs::resize_file(fixture.database, 20);
    if (kind == 4) PrivateDirectory(fixture.root).CreateFile("Cookies-journal", "retained");
    if (kind == 5) fs::remove(fixture.database);
    if (kind == 6) fs::create_symlink("Cookies", fixture.database.string() + "-wal");
    Rejected([&] { ClosedSqlite db(fixture.database); });
  }
  { Fixture fixture(false); { std::fstream stream(fixture.database, std::ios::binary | std::ios::in | std::ios::out); stream << "broken"; }
    const auto before = FixtureFingerprint(fixture.root); { ClosedSqlite db(fixture.database); Rejected([&] { Read(db); }); } Check(FixtureFingerprint(fixture.root) == before); }
  { Fixture fixture(false); ClosedSqlite db(fixture.database); PrivateDirectory(fixture.root).CreateFile("Cookies-wal", "new"); Rejected([&] { db.Verify(); }); }
  { Fixture fixture(false); ClosedSqlite db(fixture.database); Child([&] { const int fd = open(fixture.database.c_str(), O_RDWR | O_CLOEXEC); Check(fd >= 0 && pwrite(fd, "x", 1, 0) == 1); close(fd); }); Rejected([&] { Read(db); }); }
  { Fixture fixture(false); int ready[2], command[2]; Check(!pipe(ready) && !pipe(command)); const auto pid = StartWorker(fixture,"--fixture-idle",ready,command);
    close(ready[1]); close(command[0]); char byte; Check(read(ready[0], &byte, 1) == 1); const auto before = FixtureFingerprint(fixture.root);
    // A live idle connection is compatible with this primitive, proving that
    // its file locks cannot replace host shutdown and catalogue exclusion.
    { ClosedSqlite db(fixture.database); Read(db); Check(write(command[1], "x", 1) == 1 && read(ready[0], &byte, 1) == 1); db.Verify(); }
    Check(FixtureFingerprint(fixture.root) == before); Check(write(command[1], "x", 1) == 1); close(ready[0]); close(command[1]); int status = 0;
    Check(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
  }
  { Fixture fixture(true); int ready[2], release[2]; Check(!pipe(ready) && !pipe(release)); const auto pid = StartWorker(fixture,"--fixture-wal-live",ready,release);
    close(ready[1]); close(release[0]); char byte; Check(read(ready[0], &byte, 1) == 1);
    bool rejected = false; try { ClosedSqlite db(fixture.database); } catch (const StorageFailure&) { rejected = true; }
    Check(write(release[1], "x", 1) == 1); close(ready[0]); close(release[1]); int status = 0; Check(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0 && rejected);
    ClosedSqlite retried(fixture.database); Read(retried);
  }
  std::cout << "PASS closed SQLite memory VFS, WAL recovery, active transaction exclusion, idle connection counterexample, source identity and SQL bounds; SQLite " << sqlite3_libversion() << '\n'; return 0;
} catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; } }
