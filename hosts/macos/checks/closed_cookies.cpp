#include "closed_cookies.h"
#include "cookie_crypto.h"
#include "fixture_fingerprint.h"
#include "mock_cookie_crypto.h"
#include <CommonCrypto/CommonDigest.h>
#include <sqlite3.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <iostream>
#include <source_location>
#include <stdio.h>
#include <sys/wait.h>

namespace fs = std::filesystem;
using namespace starryfish::mac;
namespace {
std::string executable;
constexpr char kFixtureMarker[] = "StarryFish synthetic native Cookie fixture v1\n";
void Check(bool value, const std::source_location where = std::source_location::current()) {
  if (!value) throw std::runtime_error("synthetic Cookie check failed at " + std::to_string(where.line()));
}
template<class F> void Rejected(F action) { bool rejected = false; try { action(); } catch (const StorageFailure&) { rejected = true; } Check(rejected); }
template<class F> void Child(F action) {
  const auto pid = fork(); Check(pid >= 0); if (!pid) { try { action(); _exit(0); } catch (const std::exception& error) { std::cerr << "synthetic Cookie child: " << error.what() << '\n'; _exit(1); } catch (...) { _exit(1); } }
  int status = 0; pid_t waited; do { waited = waitpid(pid,&status,0); } while (waited < 0 && errno == EINTR);
  if (waited != pid || !WIFEXITED(status) || WEXITSTATUS(status)) std::cerr << "synthetic Cookie child status=" << status << " wait_failed=" << (waited != pid) << '\n';
  Check(waited == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
void Exec(sqlite3* db, const char* sql) { Check(sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK); }
gbrowser::SensitiveBytes Data(std::string_view text) { return gbrowser::SensitiveBytes(gbrowser::BackupBytes(text.begin(), text.end())); }
std::string_view View(const gbrowser::SensitiveBytes& data) { return {data.bytes().empty() ? "" : reinterpret_cast<const char*>(data.bytes().data()), data.bytes().size()}; }
// Source schema fixture independently declares columns in a different order.
// Readers must use inspected names, including for a completely empty table.
constexpr char kSchema[] =
    "CREATE TABLE meta(key LONGVARCHAR NOT NULL UNIQUE PRIMARY KEY,value LONGVARCHAR);"
    "INSERT INTO meta VALUES('version','24'),('last_compatible_version','24'),('mmap_status','-1');"
    "CREATE TABLE cookies(name TEXT NOT NULL,host_key TEXT NOT NULL,path TEXT NOT NULL,value TEXT NOT NULL,encrypted_value BLOB NOT NULL,"
    "top_frame_site_key TEXT NOT NULL,has_cross_site_ancestor INTEGER NOT NULL,source_scheme INTEGER NOT NULL,source_port INTEGER NOT NULL,"
    "creation_utc INTEGER NOT NULL,expires_utc INTEGER NOT NULL,is_secure INTEGER NOT NULL,is_httponly INTEGER NOT NULL,last_access_utc INTEGER NOT NULL,"
    "has_expires INTEGER NOT NULL,is_persistent INTEGER NOT NULL,priority INTEGER NOT NULL,samesite INTEGER NOT NULL,last_update_utc INTEGER NOT NULL,source_type INTEGER NOT NULL);"
    "CREATE UNIQUE INDEX cookies_unique_index ON cookies(host_key,top_frame_site_key,has_cross_site_ancestor,name,path,source_scheme,source_port);"
    "INSERT INTO cookies VALUES('session','.example.test','/','plain',x'','',0,2,443,13300000000000000,13310000000000000,1,1,13300000000000001,1,1,2,1,13300000000000002,1);";
struct Fixture {
  fs::path root, database;
  Fixture() {
    char name[] = "/private/tmp/sf-closed-cookie-XXXXXX"; const auto path = mkdtemp(name); Check(path); root = path; database = root / "Cookies";
    PrivateDirectory(root).CreateFile("cookie-fixture",kFixtureMarker); Change(kSchema);
  }
  void Change(const std::string& sql, bool crash = false) {
    const auto path = root.string(); const char* mode = crash ? "--fixture-wal" : "--fixture-sql";
    Child([&] { execl(executable.c_str(),executable.c_str(),mode,path.c_str(),sql.c_str(),static_cast<char*>(nullptr)); _exit(1); });
  }
  ~Fixture() { fs::remove_all(root); } // Only this newly generated fixture.
};
gbrowser::SensitiveBytes Decoded(std::string_view domain, std::string_view value) {
  gbrowser::BackupBytes bytes(CC_SHA256_DIGEST_LENGTH + value.size()); CC_SHA256(domain.data(), static_cast<CC_LONG>(domain.size()), bytes.data());
  std::copy(value.begin(), value.end(), bytes.begin() + CC_SHA256_DIGEST_LENGTH); return gbrowser::SensitiveBytes(std::move(bytes));
}
void Shape(const ClosedCookie& cookie) {
  Check(View(cookie.domain) == ".example.test" && View(cookie.name) == "session" && View(cookie.value) == "plain" && View(cookie.path) == "/" && View(cookie.top_frame_site).empty());
  Check(cookie.creation_utc == 13300000000000000 && cookie.expires_utc == 13310000000000000 && cookie.last_access_utc == 13300000000000001 && cookie.last_update_utc == 13300000000000002);
  Check(cookie.secure && cookie.http_only && cookie.persistent && !cookie.has_cross_site_ancestor && cookie.priority == 2 && cookie.same_site == 1 && cookie.source_scheme == 2 && cookie.source_port == 443 && cookie.source_type == 1);
}
void Writer() {
  Fixture f, target; fs::remove(target.database);
  auto clear = Decoded(".example.test", "plain"); auto cipher = fixture::MockCookieEncrypt(View(clear)); std::string hex;
  for (const auto byte : cipher.bytes()) { constexpr char digits[] = "0123456789abcdef"; hex += digits[byte >> 4]; hex += digits[byte & 15]; }
  f.Change("UPDATE cookies SET value='',encrypted_value=x'" + hex + "'");
  const auto source_before = FixtureFingerprint(f.root); std::vector<ClosedCookie> values; auto old_cipher = Data("");
  { ClosedSqlite source(f.database); values = ReadClosedCookies(source, true, fixture::MockCookieDecrypt);
    source.Read("SELECT encrypted_value FROM cookies", [&](const auto& row) { Check(row.size() == 1); old_cipher = Data(row[0].bytes); }); }
  PrivateDirectory parent(target.root); Check(values.size() == 1); Shape(values[0]);
  WriteNewCookieStore(parent, "restored", values, fixture::AlternateCookieEncrypt, fixture::AlternateCookieDecrypt);
  { ClosedSqlite database(target.root / "restored"); const auto read = ReadClosedCookies(database, true, fixture::AlternateCookieDecrypt); Check(read.size() == 1); Shape(read[0]);
    database.Read("SELECT value,encrypted_value FROM cookies", [&](const auto& row) { Check(row.size() == 2 && row[0].bytes.empty() && !row[1].bytes.empty() && row[1].bytes != View(old_cipher)); }); }
  const auto complete = FixtureFingerprint(target.root);
  Rejected([&] { WriteNewCookieStore(parent, "restored", values, fixture::AlternateCookieEncrypt, fixture::AlternateCookieDecrypt); }); Check(FixtureFingerprint(target.root) == complete);
  { ClosedSqlite database(target.root / "restored"); Rejected([&] { ReadClosedCookies(database, true, fixture::MockCookieDecrypt); }); } Check(FixtureFingerprint(target.root) == complete);
  // Source and target are different files and use different plaintext storage.
  Check(!fs::equivalent(f.database, target.root / "restored") && FixtureFingerprint(f.root) == source_before);
  { ClosedSqlite source(f.database); const auto unchanged = ReadClosedCookies(source, true, fixture::MockCookieDecrypt); Check(unchanged.size() == 1); Shape(unchanged[0]); }
  WriteNewCookieStore(parent, "empty", {}, {}, {}); { ClosedSqlite empty(target.root / "empty"); Check(ReadClosedCookies(empty, true).empty()); }
  values[0].value = Data(std::string_view("a\0b",3));
  WriteNewCookieStore(parent, "nul", values, fixture::MockCookieEncrypt, fixture::MockCookieDecrypt);
  { ClosedSqlite database(target.root / "nul"); const auto read = ReadClosedCookies(database, true, fixture::MockCookieDecrypt); Check(read.size() == 1 && View(read[0].value) == std::string_view("a\0b",3)); }
  values[0].value = Data(""); values[0].domain = Data(""); values[0].secure = false; values[0].http_only = false; values[0].persistent = false;
  values[0].expires_utc = 0; values[0].source_scheme = 1; values[0].source_port = -1; values[0].priority = 0; values[0].same_site = -1; values[0].source_type = 3;
  WriteNewCookieStore(parent, "empty-value", values, fixture::MockCookieEncrypt, fixture::MockCookieDecrypt);
  { ClosedSqlite database(target.root / "empty-value"); const auto read = ReadClosedCookies(database, true, fixture::MockCookieDecrypt); Check(read.size() == 1 && read[0].domain.bytes().empty() && read[0].value.bytes().empty() && !read[0].persistent); }
  Check(FixtureFingerprint(f.root) == source_before);
  for (int kind = 0; kind < 6; ++kind) {
    Fixture invalid; PrivateDirectory destination(invalid.root); std::vector<ClosedCookie> cookies;
    { ClosedSqlite source(invalid.database); cookies = ReadClosedCookies(source, true); }
    if (kind == 0) cookies[0].priority = 3;
    if (kind == 1) cookies[0].source_port = 65536;
    if (kind == 2) cookies[0].value = gbrowser::SensitiveBytes(gbrowser::BackupBytes(gbrowser::kBackupPayloadLimit));
    if (kind == 3) cookies.push_back({Data(View(cookies[0].domain)),Data(""),Data("session"),Data("another"),Data("/"),1,0,0,0,true,false,false,false,1,0,2,443,3});
    const auto before = FixtureFingerprint(invalid.root);
    Rejected([&] { WriteNewCookieStore(destination, "new", cookies,
        kind == 4 ? EncryptStoredCookie{} : EncryptStoredCookie{fixture::MockCookieEncrypt},
        kind == 5 ? DecryptStoredCookie{[](auto) { return Data("wrong"); }} : DecryptStoredCookie{fixture::MockCookieDecrypt}); });
    Check(!fs::exists(invalid.root / "new") && FixtureFingerprint(invalid.root) == before);
  }
  for (const auto suffix : {"", "-wal", "-shm", "-journal"}) {
    Fixture existing; PrivateDirectory directory(existing.root); directory.CreateFile(std::string("new") + suffix, "existing"); const auto before = FixtureFingerprint(existing.root);
    Rejected([&] { WriteNewCookieStore(directory,"new",{}, {}, {}); }); Check(FixtureFingerprint(existing.root) == before);
  }
  { Fixture destination, victim; PrivateDirectory directory(destination.root); const auto before = FixtureFingerprint(victim.root);
    fs::create_symlink(victim.database, destination.root / "new"); Rejected([&] { WriteNewCookieStore(directory,"new",{}, {}, {}); });
    Check(fs::read_symlink(destination.root / "new") == victim.database && FixtureFingerprint(victim.root) == before);
  }
  { Fixture destination; PrivateDirectory directory(destination.root); directory.CreateChild("new"); const auto before = FixtureFingerprint(destination.root);
    Rejected([&] { WriteNewCookieStore(directory,"new",{}, {}, {}); }); Check(FixtureFingerprint(destination.root) == before);
    for (const std::string leaf : {"", ".", "..", "../outside", "a/b"}) Rejected([&] { WriteNewCookieStore(directory,leaf,{}, {}, {}); });
    Check(FixtureFingerprint(destination.root) == before);
  }
  { Fixture interrupted; PrivateDirectory destination(interrupted.root); bool unknown = false;
    try { WriteNewCookieStore(destination, "partial", {}, {}, {}, [] { throw StorageFailure(); }); } catch (const StorageFailure& e) { unknown = e.outcome == WriteOutcome::Unknown; }
    Check(unknown && fs::is_regular_file(interrupted.root / "partial")); const auto before = FixtureFingerprint(interrupted.root);
    Rejected([&] { WriteNewCookieStore(destination, "partial", {}, {}, {}); }); Check(FixtureFingerprint(interrupted.root) == before);
    const auto path = interrupted.root.string();
    const auto pid = fork(); Check(pid >= 0);
    if (!pid) { execl(executable.c_str(),executable.c_str(),"--fixture-crash-writer",path.c_str(),static_cast<char*>(nullptr)); _exit(1); }
    int status = 0; pid_t waited; do { waited = waitpid(pid,&status,0); } while (waited < 0 && errno == EINTR);
    Check(waited == pid && WIFEXITED(status) && WEXITSTATUS(status) == 89);
    Check(fs::is_regular_file(interrupted.root / "crashed"));
  }
  { Fixture changed; PrivateDirectory parent(changed.root); bool unknown = false;
    try { WriteNewCookieStore(parent,"new",{}, {}, {}, [&] { parent.CreateFile("new-wal","foreign evidence"); }); } catch (const StorageFailure& e) { unknown = e.outcome == WriteOutcome::Unknown; }
    Check(unknown && fs::is_regular_file(changed.root / "new") && parent.Read("new-wal") == "foreign evidence");
    const auto before = FixtureFingerprint(changed.root); Rejected([&] { WriteNewCookieStore(parent,"new",{}, {}, {}); }); Check(FixtureFingerprint(changed.root) == before);
  }
}
void Actual(int argc, char** argv) {
  Check((argc == 3 && std::string(argv[2]) == "closed") || (argc == 4 && std::string(argv[2]) == "rebuild"));
  const fs::path root(argv[1]); PrivateDirectory directory(root); std::unique_ptr<PrivateDirectory> destination;
  constexpr char marker[] = "StarryFish synthetic P0 mock-keychain v2"; Check(directory.Read("starryfish-p0-synthetic") == std::string(marker, sizeof(marker)));
  if (argc == 4) {
    destination = std::make_unique<PrivateDirectory>(argv[3]);
    Check(destination->Read("starryfish-p0-synthetic") == std::string(marker,sizeof(marker)) &&
        destination->Read("cookie-bootstrap-ready") == "StarryFish synthetic empty Cookie bootstrap v1\n" && destination->path() != root &&
        destination->path().string().rfind(root.string() + '/',0) != 0 && root.string().rfind(destination->path().string() + '/',0) != 0);
    FixtureFingerprint(destination->path());
  }
  const auto before = FixtureFingerprint(root);
  CookieCryptor crypt(Data("mock_password"));
  const auto decrypt = [&](auto ciphertext) { return crypt.Decrypt(ciphertext); };
  const auto encrypt = [&](auto plaintext) { return crypt.Encrypt(plaintext); };
  std::vector<ClosedCookie> cookies;
  { ClosedSqlite db(root / "Default/Cookies"); bool decrypted = false;
    Check(ReadClosedCookies(db, false, [&](auto) -> gbrowser::SensitiveBytes { decrypted = true; throw StorageFailure(); }).empty() && !decrypted);
    size_t decrypt_count = 0;
    cookies = ReadClosedCookies(db, true, [&](auto ciphertext) { ++decrypt_count; return decrypt(ciphertext); });
    Check(cookies.size() == 2 && decrypt_count == 2); bool durable = false, websocket = false;
    for (const auto& cookie : cookies) {
      Check(View(cookie.domain) == "fixture.starryfish.invalid" && View(cookie.path) == "/" && View(cookie.top_frame_site).empty());
      if (View(cookie.name) == "starryfish_p0") { Check(!durable && View(cookie.value) == "synthetic" && cookie.persistent); durable = true; }
      else { Check(View(cookie.name) == "ws_fixture" && !websocket && View(cookie.value) == "synthetic-secret" && !cookie.persistent && cookie.http_only); websocket = true; }
    } Check(durable && websocket); db.Verify();
  } Check(FixtureFingerprint(root) == before);
  if (destination) {
    PrivateDirectory browser(destination->path() / "Default");
    // Preserve CEF's own empty database; never replace a populated target.
    { ClosedSqlite empty(browser.path() / "Cookies"); Check(ReadClosedCookies(empty,true,decrypt).empty()); empty.Verify(); }
    destination->CreateChild("cookie-bootstrap-empty"); PrivateDirectory empty(destination->path() / "cookie-bootstrap-empty");
    for (const auto* suffix : {"", "-wal", "-shm", "-journal"}) {
      const auto name = std::string("Cookies") + suffix; struct stat entry{};
      if (fstatat(browser.fd(),name.c_str(),&entry,AT_SYMLINK_NOFOLLOW)) { Check(errno == ENOENT && *suffix); continue; }
      Check(S_ISREG(entry.st_mode) && entry.st_uid == getuid() && entry.st_nlink == 1 && !(entry.st_mode & 077));
      Check(!renameatx_np(browser.fd(),name.c_str(),empty.fd(),name.c_str(),RENAME_EXCL));
    }
    Check(!fsync(browser.fd()) && !fsync(empty.fd()) && !fsync(destination->fd()));
    WriteNewCookieStore(browser,"Cookies",cookies,encrypt,decrypt);
    destination->CreateFile("cookie-storage-restored", "StarryFish synthetic logical Cookie restore v1\n");
    Check(FixtureFingerprint(root) == before && !fs::equivalent(root / "Default/Cookies", browser.path() / "Cookies"));
    std::cout << "RESTORE cookies=" << cookies.size() << "\nPASS logical Cookie rebuilt into independent encrypted synthetic DB; source unchanged\n"; return;
  }
  std::cout << "PASS actual Cookie schema-24 logical values, domain binding, no-login omission without decryption and unchanged complete synthetic source\n";
}
}
int main(int argc, char** argv) { try {
  umask(0077); executable = fs::canonical(argv[0]).string();
  if (argc >= 3 && std::string_view(argv[1]).starts_with("--fixture-")) {
    PrivateDirectory root(argv[2]); Check(root.path().filename().string().starts_with("sf-closed-cookie-") && root.Read("cookie-fixture") == kFixtureMarker);
    const auto mode = std::string_view(argv[1]);
    if (mode == "--fixture-crash-writer") { Check(argc == 3); WriteNewCookieStore(root,"crashed",{}, {}, {}, [] { _exit(89); }); Check(false); }
    Check(argc == 4 && (mode == "--fixture-sql" || mode == "--fixture-wal") && std::string_view(argv[3]).size() <= 65536);
    sqlite3* db = nullptr; Check(sqlite3_open((root.path() / "Cookies").c_str(),&db) == SQLITE_OK); Exec(db,argv[3]);
    if (mode == "--fixture-wal") _exit(0); Check(sqlite3_close(db) == SQLITE_OK); return 0;
  }
  if (argc != 1) { Actual(argc, argv); return 0; }
  Writer();
  { Fixture f; const auto before = FixtureFingerprint(f.root);
    { ClosedSqlite db(f.database); const auto values = ReadClosedCookies(db, true); Check(values.size() == 1); Shape(values[0]); Check(ReadClosedCookies(db, false).empty()); }
    Check(FixtureFingerprint(f.root) == before);
  }
  { Fixture f; f.Change("DELETE FROM cookies"); const auto before = FixtureFingerprint(f.root);
    { ClosedSqlite db(f.database); Check(ReadClosedCookies(db, true).empty()); } Check(FixtureFingerprint(f.root) == before);
  }
  { Fixture f; f.Change("UPDATE cookies SET value='',encrypted_value=x'010203'"); const auto before = FixtureFingerprint(f.root);
    { ClosedSqlite db(f.database); bool called = false;
      Check(ReadClosedCookies(db, false, [&](auto) -> gbrowser::SensitiveBytes { called = true; throw StorageFailure(); }).empty() && !called);
      const auto values = ReadClosedCookies(db, true, [&](auto ciphertext) { Check(ciphertext == std::string_view("\1\2\3",3)); return Decoded(".example.test", std::string_view("a\0b",3)); });
      Check(values.size() == 1 && View(values[0].value) == std::string_view("a\0b",3));
    } Check(FixtureFingerprint(f.root) == before);
  }
  for (int mode = 0; mode < 3; ++mode) {
    Fixture f; f.Change("UPDATE cookies SET value='',encrypted_value=x'010203'"); const auto before = FixtureFingerprint(f.root);
    { ClosedSqlite db(f.database); Rejected([&] { ReadClosedCookies(db, true, mode == 0 ? DecryptStoredCookie{} : DecryptStoredCookie{[&](auto) { return mode == 1 ? Data("too short") : Decoded("different.example", "value"); }}); }); }
    Check(FixtureFingerprint(f.root) == before);
  }
  { Fixture f; f.Change("PRAGMA journal_mode=WAL; PRAGMA wal_autocheckpoint=0;"
          "INSERT INTO cookies SELECT name,host_key,path,value,encrypted_value,'https://top.example',0,source_scheme,source_port,creation_utc,expires_utc,is_secure,is_httponly,last_access_utc,has_expires,is_persistent,priority,samesite,last_update_utc,source_type FROM cookies;"
          "INSERT INTO cookies SELECT name,host_key,path,value,encrypted_value,top_frame_site_key,1,source_scheme,source_port,creation_utc,expires_utc,is_secure,is_httponly,last_access_utc,has_expires,is_persistent,priority,samesite,last_update_utc,source_type FROM cookies WHERE top_frame_site_key<>'';"
          "INSERT INTO cookies SELECT name,host_key,path,value,encrypted_value,top_frame_site_key,has_cross_site_ancestor,source_scheme,8443,creation_utc,expires_utc,is_secure,is_httponly,last_access_utc,has_expires,is_persistent,priority,samesite,last_update_utc,source_type FROM cookies WHERE top_frame_site_key='';", true);
    const auto before = FixtureFingerprint(f.root); Fixture target; fs::remove(target.database); PrivateDirectory parent(target.root);
    { ClosedSqlite db(f.database); const auto values = ReadClosedCookies(db, true); Check(values.size() == 4);
      WriteNewCookieStore(parent,"Cookies",values,fixture::MockCookieEncrypt,fixture::MockCookieDecrypt);
      ClosedSqlite restored(target.database); Check(ReadClosedCookies(restored,true,fixture::MockCookieDecrypt).size() == 4);
    } Check(FixtureFingerprint(f.root) == before);
  }
  for (const char* sql : {"UPDATE meta SET value='23' WHERE key='version'", "UPDATE meta SET value='25' WHERE key='last_compatible_version'", "DELETE FROM meta WHERE key='version'", "INSERT INTO meta VALUES('unknown_metadata','retained')", "UPDATE meta SET value='-3' WHERE key='mmap_status'", "UPDATE meta SET value='invalid' WHERE key='mmap_status'",
      "ALTER TABLE cookies ADD COLUMN unknown TEXT", "ALTER TABLE cookies DROP COLUMN last_update_utc", "UPDATE cookies SET value='both',encrypted_value=x'01'",
      "UPDATE cookies SET priority=3", "UPDATE cookies SET samesite=4", "UPDATE cookies SET source_scheme=3", "UPDATE cookies SET source_type=4", "UPDATE cookies SET source_port=65536",
      "UPDATE cookies SET is_secure=2", "UPDATE cookies SET has_expires=0", "UPDATE cookies SET has_cross_site_ancestor=-1", "UPDATE cookies SET name=x'01'", "UPDATE cookies SET encrypted_value='text'",
      "CREATE TABLE unknown(value)", "DROP INDEX cookies_unique_index", "DROP INDEX cookies_unique_index; INSERT INTO cookies SELECT * FROM cookies; CREATE INDEX cookies_unique_index ON cookies(name)"}) {
    Fixture f; f.Change(sql); const auto before = FixtureFingerprint(f.root);
    { ClosedSqlite db(f.database); Rejected([&] { ReadClosedCookies(db, true); }); } Check(FixtureFingerprint(f.root) == before);
  }
  // Even an empty table must reject unknown columns before emitting a snapshot.
  { Fixture f; f.Change("DELETE FROM cookies; ALTER TABLE cookies ADD COLUMN unknown"); ClosedSqlite db(f.database); Rejected([&] { ReadClosedCookies(db, false); }); }
  std::cout << "PASS logical Cookie schema/identity, decryption/projection, fresh encrypted reconstruction, target-key change, no overwrite and failure evidence\n"; return 0;
} catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; } }
