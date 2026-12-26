#include "closed_cookies.h"
#include "backup_crypto.h"
#include "closed_source_locks.h"
#include "local_store.h"
#include <CommonCrypto/CommonDigest.h>
#include <sqlite3.h>
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <map>
#include <sys/stat.h>
#include <tuple>
#include <unistd.h>

namespace starryfish::mac {
namespace {
constexpr size_t kDiskBudget = 64 * 1024 * 1024;
void Need(bool value) { if (!value) throw StorageFailure(); }
std::string_view View(const gbrowser::SensitiveBytes& value) {
  return {value.bytes().empty() ? "" : reinterpret_cast<const char*>(value.bytes().data()), value.bytes().size()};
}
using Identity = std::tuple<std::string_view, std::string_view, bool, std::string_view, std::string_view, int, int>;
Identity Key(const ClosedCookie& cookie) {
  return {View(cookie.domain), View(cookie.top_frame_site), cookie.has_cross_site_ancestor,
      View(cookie.name), View(cookie.path), cookie.source_scheme, cookie.source_port};
}
bool Same(const ClosedCookie& a, const ClosedCookie& b) {
  return Key(a) == Key(b) && a.value.bytes() == b.value.bytes() &&
      std::tie(a.creation_utc,a.expires_utc,a.last_access_utc,a.last_update_utc,a.secure,a.http_only,a.persistent,a.priority,a.same_site,a.source_type) ==
      std::tie(b.creation_utc,b.expires_utc,b.last_access_utc,b.last_update_utc,b.secure,b.http_only,b.persistent,b.priority,b.same_site,b.source_type);
}
void Charge(size_t& total, size_t size) { Need(size <= gbrowser::kBackupPayloadLimit - total); total += size; }
void Absent(const PrivateDirectory& directory, const std::string& leaf) {
  directory.Verify();
  for (const auto& suffix : {"", "-wal", "-shm", "-journal"}) {
    struct stat st{}; Need(fstatat(directory.fd(), (leaf + suffix).c_str(), &st, AT_SYMLINK_NOFOLLOW) && errno == ENOENT);
  }
}
void Same(const struct stat& a, const struct stat& b) {
  Need(a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_mode == b.st_mode && a.st_uid == b.st_uid && a.st_nlink == b.st_nlink &&
      a.st_size == b.st_size && a.st_mtimespec.tv_sec == b.st_mtimespec.tv_sec && a.st_mtimespec.tv_nsec == b.st_mtimespec.tv_nsec &&
      a.st_ctimespec.tv_sec == b.st_ctimespec.tv_sec && a.st_ctimespec.tv_nsec == b.st_ctimespec.tv_nsec);
}
void CheckTarget(const PrivateDirectory& parent, const std::string& leaf, const struct stat& original) {
  parent.Verify(); struct stat named{}; Need(!fstatat(parent.fd(), leaf.c_str(), &named, AT_SYMLINK_NOFOLLOW)); Same(original, named);
  for (const auto& suffix : {"-wal", "-shm", "-journal"}) Need(fstatat(parent.fd(), (leaf + suffix).c_str(), &named, AT_SYMLINK_NOFOLLOW) && errno == ENOENT);
}
struct Database { sqlite3* value = nullptr; ~Database() { if (value) sqlite3_close_v2(value); } };
struct Statement { sqlite3_stmt* value = nullptr; ~Statement() { if (value) sqlite3_finalize(value); } };
struct Image {
  unsigned char* data = nullptr; sqlite3_int64 size = 0;
  ~Image() { if (data) { if (size > 0) gbrowser::backup_crypto::Erase(data, size); sqlite3_free(data); } }
};
struct File { int fd = -1; ~File() { if (fd >= 0) close(fd); } };
void Execute(sqlite3* db, const char* text) { Need(sqlite3_exec(db, text, nullptr, nullptr, nullptr) == SQLITE_OK); }
constexpr char kSchema[] =
    "CREATE TABLE meta(key LONGVARCHAR NOT NULL UNIQUE PRIMARY KEY,value LONGVARCHAR);"
    "INSERT INTO meta VALUES('version','24'),('last_compatible_version','24'),('mmap_status','-1');"
    "CREATE TABLE cookies(creation_utc INTEGER NOT NULL,host_key TEXT NOT NULL,top_frame_site_key TEXT NOT NULL,name TEXT NOT NULL,"
    "value TEXT NOT NULL,encrypted_value BLOB NOT NULL,path TEXT NOT NULL,expires_utc INTEGER NOT NULL,is_secure INTEGER NOT NULL,"
    "is_httponly INTEGER NOT NULL,last_access_utc INTEGER NOT NULL,has_expires INTEGER NOT NULL,is_persistent INTEGER NOT NULL,"
    "priority INTEGER NOT NULL,samesite INTEGER NOT NULL,source_scheme INTEGER NOT NULL,source_port INTEGER NOT NULL,"
    "last_update_utc INTEGER NOT NULL,source_type INTEGER NOT NULL,has_cross_site_ancestor INTEGER NOT NULL);"
    "CREATE UNIQUE INDEX cookies_unique_index ON cookies(host_key,top_frame_site_key,has_cross_site_ancestor,name,path,source_scheme,source_port);";
}
void WriteNewCookieStore(const PrivateDirectory& parent, const std::string& leaf, const std::vector<ClosedCookie>& cookies,
    const EncryptStoredCookie& encrypt, const DecryptStoredCookie& decrypt, const std::function<void()>& after_persisted) {
  Need(!leaf.empty() && leaf.size() <= 128 && leaf != "." && leaf != ".." &&
      leaf.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == leaf.npos);
  Absent(parent, leaf); Need(cookies.size() <= 65536 && (cookies.empty() || (encrypt && decrypt)));
  size_t logical = 0; std::map<Identity, const ClosedCookie*> expected;
  for (const auto& cookie : cookies) {
    Charge(logical, 13 * sizeof(int64_t));
    for (const auto* value : {&cookie.domain,&cookie.top_frame_site,&cookie.name,&cookie.value,&cookie.path}) Charge(logical, value->bytes().size());
    Need(cookie.priority >= 0 && cookie.priority <= 2 && cookie.same_site >= -1 && cookie.same_site <= 3 &&
        cookie.source_scheme >= 0 && cookie.source_scheme <= 2 && cookie.source_port >= -1 && cookie.source_port <= 65535 &&
        cookie.source_type >= 0 && cookie.source_type <= 3 && expected.emplace(Key(cookie), &cookie).second);
  }
  Image image;
  { Database database; Need(sqlite3_open_v2(":memory:", &database.value, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_MEMORY | SQLITE_OPEN_NOMUTEX, nullptr) == SQLITE_OK);
    auto* db = database.value; sqlite3_limit(db, SQLITE_LIMIT_LENGTH, gbrowser::kBackupPayloadLimit);
    sqlite3_limit(db, SQLITE_LIMIT_COLUMN, 64); sqlite3_limit(db, SQLITE_LIMIT_ATTACHED, 0);
    Execute(db, "PRAGMA page_size=4096; PRAGMA max_page_count=16384; PRAGMA temp_store=MEMORY; PRAGMA journal_mode=MEMORY; BEGIN IMMEDIATE");
    Execute(db, kSchema); size_t physical_rows = 0;
    { Statement statement;
      Need(sqlite3_prepare_v2(db, "INSERT INTO cookies VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)", -1, &statement.value, nullptr) == SQLITE_OK);
      const auto integer = [&](int index, int64_t value) { Need(sqlite3_bind_int64(statement.value, index, value) == SQLITE_OK); };
      const auto text = [&](int index, std::string_view value) { Need(sqlite3_bind_text(statement.value, index, value.data(), static_cast<int>(value.size()), SQLITE_TRANSIENT) == SQLITE_OK); };
      for (const auto& cookie : cookies) {
        gbrowser::BackupBytes bytes(CC_SHA256_DIGEST_LENGTH + cookie.value.bytes().size());
        CC_SHA256(View(cookie.domain).data(), static_cast<CC_LONG>(cookie.domain.bytes().size()), bytes.data());
        std::copy(cookie.value.bytes().begin(), cookie.value.bytes().end(), bytes.begin() + CC_SHA256_DIGEST_LENGTH);
        gbrowser::SensitiveBytes plain(std::move(bytes)); auto cipher = encrypt(View(plain));
        Need(!cipher.bytes().empty() && cipher.bytes().size() <= gbrowser::kBackupPayloadLimit);
        auto checked = decrypt(View(cipher)); Need(checked.bytes() == plain.bytes());
        Charge(physical_rows, 14 * sizeof(int64_t));
        for (const auto* value : {&cookie.domain,&cookie.top_frame_site,&cookie.name,&cookie.path}) Charge(physical_rows, value->bytes().size());
        Charge(physical_rows, cipher.bytes().size());
        Need(sqlite3_reset(statement.value) == SQLITE_OK && sqlite3_clear_bindings(statement.value) == SQLITE_OK);
        integer(1,cookie.creation_utc); text(2,View(cookie.domain)); text(3,View(cookie.top_frame_site)); text(4,View(cookie.name)); text(5,"");
        Need(sqlite3_bind_blob(statement.value, 6, cipher.bytes().data(), static_cast<int>(cipher.bytes().size()), SQLITE_TRANSIENT) == SQLITE_OK);
        text(7,View(cookie.path)); integer(8,cookie.expires_utc); integer(9,cookie.secure); integer(10,cookie.http_only); integer(11,cookie.last_access_utc);
        integer(12,cookie.persistent); integer(13,cookie.persistent); integer(14,cookie.priority); integer(15,cookie.same_site);
        integer(16,cookie.source_scheme); integer(17,cookie.source_port); integer(18,cookie.last_update_utc); integer(19,cookie.source_type); integer(20,cookie.has_cross_site_ancestor);
        Need(sqlite3_step(statement.value) == SQLITE_DONE);
      }
    }
    Execute(db, "COMMIT"); image.data = sqlite3_serialize(db, "main", &image.size, 0);
    Need(image.data && image.size >= 100 && image.size <= static_cast<sqlite3_int64>(kDiskBudget));
  }
  bool created = false; struct stat published{};
  try {
    { auto& registry = closed_source::All(); std::lock_guard guard(registry.mutex); Absent(parent, leaf);
      File output; output.fd = openat(parent.fd(), leaf.c_str(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
      Need(output.fd >= 0); created = true; struct stat initial{};
      Need(!fstat(output.fd, &initial) && S_ISREG(initial.st_mode) && initial.st_uid == getuid() && initial.st_nlink == 1 && !(initial.st_mode & 077) && initial.st_size == 0);
      size_t at = 0;
      while (at < static_cast<size_t>(image.size)) { const auto count = write(output.fd, image.data + at, image.size - at); if (count < 0 && errno == EINTR) continue; Need(count > 0); at += count; }
      Need(!fsync(output.fd) && !fstat(output.fd, &published) && published.st_dev == initial.st_dev && published.st_ino == initial.st_ino &&
          published.st_mode == initial.st_mode && published.st_uid == initial.st_uid && published.st_nlink == 1 && published.st_size == image.size);
      Need(!fsync(parent.fd())); CheckTarget(parent, leaf, published);
    }
    if (after_persisted) after_persisted(); CheckTarget(parent, leaf, published);
    { ClosedSqlite target(parent.path() / leaf); const auto restored = ReadClosedCookies(target, true, decrypt); Need(restored.size() == expected.size());
      for (const auto& cookie : restored) { const auto found = expected.find(Key(cookie)); Need(found != expected.end() && Same(*found->second, cookie)); expected.erase(found); }
      Need(expected.empty()); target.Verify();
    }
    CheckTarget(parent, leaf, published);
  } catch (...) { if (created) throw StorageFailure(WriteOutcome::Unknown); throw; }
}
}
