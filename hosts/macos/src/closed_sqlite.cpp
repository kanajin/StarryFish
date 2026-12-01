#include "closed_sqlite.h"
#include "backup.h"
#include "backup_crypto.h"
#include "local_store.h"
#include "closed_source_locks.h"
#include <sqlite3.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <sys/stat.h>
#include <unistd.h>

namespace starryfish::mac {
namespace {
constexpr size_t kDiskBudget = 64 * 1024 * 1024;
void Need(bool value) { if (!value) throw StorageFailure(); }
void Same(const struct stat& a, const struct stat& b) {
  Need(a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_mode == b.st_mode && a.st_uid == b.st_uid &&
      a.st_nlink == b.st_nlink && a.st_size == b.st_size &&
      a.st_mtimespec.tv_sec == b.st_mtimespec.tv_sec && a.st_mtimespec.tv_nsec == b.st_mtimespec.tv_nsec &&
      a.st_ctimespec.tv_sec == b.st_ctimespec.tv_sec && a.st_ctimespec.tv_nsec == b.st_ctimespec.tv_nsec);
}
struct stat Regular(int fd) {
  struct stat st{}; Need(!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 &&
      st.st_uid == getuid() && !(st.st_mode & 077) && st.st_size >= 0 && static_cast<uint64_t>(st.st_size) <= kDiskBudget);
  return st;
}
struct File { int fd; struct stat identity; ~File() { close(fd); } };
struct Buffer {
  std::vector<unsigned char> bytes;
  ~Buffer() { if (!bytes.empty()) gbrowser::backup_crypto::Erase(bytes.data(), bytes.size()); }
};
uint32_t Word(const unsigned char* p, bool little = false) {
  if (little) return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]);
}
void ValidateWal(const Buffer& main, const Buffer& wal) {
  if (wal.bytes.empty()) return;
  const auto& bytes = wal.bytes; Need(bytes.size() >= 32 && main.bytes.size() >= 100);
  const auto* header = bytes.data(); const auto magic = Word(header); Need(magic == 0x377f0682 || magic == 0x377f0683);
  const bool little = magic == 0x377f0682; const auto page = Word(header + 8);
  const auto encoded_page = uint32_t(main.bytes[16]) * 256 + main.bytes[17];
  Need(Word(header + 4) == 3007000 && page >= 512 && page <= 65536 && !(page & (page - 1)) &&
      page == (encoded_page == 1 ? 65536 : encoded_page) && main.bytes[18] == 2 && main.bytes[19] == 2);
  uint32_t first = 0, second = 0;
  const auto checksum = [&](const unsigned char* input, size_t size) {
    for (size_t at = 0; at < size; at += 8) { first += Word(input + at, little) + second; second += Word(input + at + 4, little) + first; }
  };
  checksum(header, 24); Need(first == Word(header + 24) && second == Word(header + 28));
  for (size_t at = 32; at < bytes.size(); at += 24 + page) {
    Need(bytes.size() - at >= 24); const auto* frame = header + at;
    // Reused WALs can retain old-salt frames beyond the new valid prefix.
    if (memcmp(frame + 8, header + 16, 8)) break;
    Need(bytes.size() - at >= 24 + page && Word(frame) > 0 && Word(frame) <= kDiskBudget / page && Word(frame + 4) <= kDiskBudget / page);
    checksum(frame, 8); checksum(frame + 24, page);
    Need(first == Word(frame + 16) && second == Word(frame + 20));
  }
}
// One connection over private copies. SQLite builds its own heap WAL index in
// EXCLUSIVE mode; no source SHM is mapped and no filesystem VFS can be reached.
struct Image {
  sqlite3_vfs vfs{};
  std::string name;
  std::map<std::string, Buffer> files;
  bool write_attempted = false;
  struct Handle { sqlite3_file base; const Buffer* buffer; bool* write_attempted; };
  static Handle& H(sqlite3_file* f) { return *reinterpret_cast<Handle*>(f); }
  static const sqlite3_io_methods* Methods() {
    static const sqlite3_io_methods methods{
      1,
      [](sqlite3_file*) { return SQLITE_OK; },
      [](sqlite3_file* f, void* out, int amount, sqlite3_int64 offset) {
        if (amount < 0 || offset < 0) return SQLITE_IOERR_READ;
        const auto& bytes = H(f).buffer->bytes;
        const auto count = offset < static_cast<sqlite3_int64>(bytes.size()) ? std::min<size_t>(amount, bytes.size() - offset) : 0;
        if (count) memcpy(out, bytes.data() + offset, count);
        if (count < static_cast<size_t>(amount)) { memset(static_cast<char*>(out) + count, 0, amount - count); return SQLITE_IOERR_SHORT_READ; }
        return SQLITE_OK;
      },
      [](sqlite3_file* f, const void*, int, sqlite3_int64) { *H(f).write_attempted = true; return SQLITE_READONLY; },
      [](sqlite3_file* f, sqlite3_int64) { *H(f).write_attempted = true; return SQLITE_READONLY; },
      [](sqlite3_file*, int) { return SQLITE_OK; },
      [](sqlite3_file* f, sqlite3_int64* size) { *size = H(f).buffer->bytes.size(); return SQLITE_OK; },
      [](sqlite3_file*, int) { return SQLITE_OK; },
      [](sqlite3_file*, int) { return SQLITE_OK; },
      [](sqlite3_file*, int* locked) { *locked = 0; return SQLITE_OK; },
      [](sqlite3_file*, int, void*) { return SQLITE_NOTFOUND; },
      [](sqlite3_file*) { return 4096; },
      [](sqlite3_file*) { return 0; }
    }; return &methods;
  }
  Image() {
    static std::atomic<uint64_t> sequence{0}; name = "starryfish-memory-sqlite-" + std::to_string(getpid()) + '-' + std::to_string(++sequence);
    vfs.iVersion = 1; vfs.szOsFile = sizeof(Handle); vfs.mxPathname = 64; vfs.zName = name.c_str(); vfs.pAppData = this;
    vfs.xOpen = [](sqlite3_vfs* v, const char* path, sqlite3_file* f, int flags, int* actual) {
      f->pMethods = nullptr; if (!path) return SQLITE_CANTOPEN;
      auto& image = *static_cast<Image*>(v->pAppData); const auto found = std::find_if(image.files.begin(), image.files.end(), [&](const auto& file) { return file.first == path; });
      if (found == image.files.end() || !(flags & (SQLITE_OPEN_MAIN_DB | SQLITE_OPEN_WAL))) return SQLITE_CANTOPEN;
      auto& h = H(f); h.buffer = &found->second; h.write_attempted = &image.write_attempted; h.base.pMethods = Methods(); if (actual) *actual = flags; return SQLITE_OK;
    };
    vfs.xDelete = [](sqlite3_vfs* v, const char*, int) { static_cast<Image*>(v->pAppData)->write_attempted = true; return SQLITE_READONLY; };
    vfs.xAccess = [](sqlite3_vfs* v, const char* path, int, int* exists) { const auto& files = static_cast<Image*>(v->pAppData)->files; *exists = path && std::any_of(files.begin(), files.end(), [&](const auto& file) { return file.first == path; }); return SQLITE_OK; };
    vfs.xFullPathname = [](sqlite3_vfs*, const char* path, int size, char* out) { if (!path || strcmp(path, "/main") || size < 6) return SQLITE_CANTOPEN; memcpy(out, "/main", 6); return SQLITE_OK; };
    vfs.xRandomness = [](sqlite3_vfs*, int size, char* out) { auto* system = sqlite3_vfs_find(nullptr); return system->xRandomness(system, size, out); };
    vfs.xSleep = [](sqlite3_vfs*, int) { return 0; };
    vfs.xCurrentTime = [](sqlite3_vfs*, double* time) { auto* system = sqlite3_vfs_find(nullptr); return system->xCurrentTime(system, time); };
    vfs.xGetLastError = [](sqlite3_vfs*, int size, char* out) { if (size > 0) *out = 0; return 0; };
    Need(sqlite3_vfs_register(&vfs, 0) == SQLITE_OK);
  }
  ~Image() { sqlite3_vfs_unregister(&vfs); }
};
struct Database { sqlite3* value = nullptr; ~Database() { if (value) sqlite3_close_v2(value); } };
struct Statement { sqlite3_stmt* value = nullptr; ~Statement() { if (value) sqlite3_finalize(value); } };
void Execute(sqlite3* db, const char* sql) { Need(sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK); }
}
struct ClosedSqlite::Platform {
  PrivateDirectory directory;
  std::string leaf;
  std::map<std::string, std::unique_ptr<File>> files;
  const pid_t owner = getpid();
  mutable bool failed = false;
  Platform(const std::filesystem::path& path) : directory(path.parent_path()), leaf(path.filename().string()) {
    Need(!leaf.empty() && leaf != "." && leaf != ".." && leaf.size() <= 128 && leaf.find('\0') == leaf.npos);
    auto& registry = closed_source::All(); std::lock_guard guard(registry.mutex);
    try {
      size_t total = 0;
      for (const auto& suffix : {"", "-wal", "-shm", "-journal"}) {
        const std::string name = leaf + suffix; struct stat named{};
        if (fstatat(directory.fd(), name.c_str(), &named, AT_SYMLINK_NOFOLLOW)) { Need(*suffix && errno == ENOENT); continue; }
        Need(S_ISREG(named.st_mode) && named.st_nlink == 1 && named.st_uid == getuid() && !(named.st_mode & 077));
        Need(!registry.held.count({named.st_dev, named.st_ino}));
        std::unique_ptr<File> file(new File{-1, {}});
        const int fd = file->fd = openat(directory.fd(), name.c_str(), O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC); Need(fd >= 0);
        file->identity = Regular(fd); Same(named, file->identity);
        if (std::string_view(suffix) == "-journal") Need(named.st_size == 0);
        Need(static_cast<uint64_t>(named.st_size) <= kDiskBudget - total); total += named.st_size;
        struct flock lock{}; lock.l_type = F_WRLCK; lock.l_whence = SEEK_SET; Need(!fcntl(fd, F_SETLK, &lock));
        files.emplace(name, std::move(file));
      }
      Need(files.count(leaf) && files.at(leaf)->identity.st_size >= 100); Verify();
      for (const auto& [name, file] : files) registry.held.insert({file->identity.st_dev, file->identity.st_ino});
    } catch (...) { for (const auto& [name, file] : files) registry.held.erase({file->identity.st_dev, file->identity.st_ino}); files.clear(); throw; }
  }
  ~Platform() {
    auto& registry = closed_source::All(); std::lock_guard guard(registry.mutex);
    for (auto& [name, file] : files) { const auto identity = file->identity; file.reset(); registry.held.erase({identity.st_dev, identity.st_ino}); }
  }
  void Verify() const {
    Need(!failed && owner == getpid()); directory.Verify();
    for (const auto& suffix : {"", "-wal", "-shm", "-journal"}) {
      const std::string name = leaf + suffix; struct stat named{}; const auto found = files.find(name);
      if (found == files.end()) Need(fstatat(directory.fd(), name.c_str(), &named, AT_SYMLINK_NOFOLLOW) && errno == ENOENT);
      else { Need(!fstatat(directory.fd(), name.c_str(), &named, AT_SYMLINK_NOFOLLOW)); Same(found->second->identity, named); Same(named, Regular(found->second->fd)); }
    }
  }
};
ClosedSqlite::ClosedSqlite(const std::filesystem::path& database) : platform_(std::make_unique<Platform>(database)) {}
ClosedSqlite::~ClosedSqlite() = default;
void ClosedSqlite::Verify() const { try { platform_->Verify(); } catch (...) { platform_->failed = true; throw; } }
void ClosedSqlite::Read(std::string_view sql, const std::function<void(const std::vector<ClosedSqliteCell>&)>& consume,
    const std::function<void(const std::vector<std::string_view>&)>& inspect_columns) const {
  try {
    auto& state = *platform_; state.Verify(); Need(consume && !sql.empty() && sql.size() <= 16384 && sql.find('\0') == sql.npos);
    Image image;
    for (const auto& [name, file] : state.files) {
      if (name == state.leaf + "-shm" || name == state.leaf + "-journal") continue;
      auto& bytes = image.files[name == state.leaf ? "/main" : "/main-wal"].bytes; bytes.resize(file->identity.st_size);
      size_t at = 0;
      while (at < bytes.size()) { const auto count = pread(file->fd, bytes.data() + at, bytes.size() - at, at); if (count < 0 && errno == EINTR) continue; Need(count > 0); at += count; }
    }
    if (image.files.count("/main-wal")) ValidateWal(image.files.at("/main"), image.files.at("/main-wal"));
    state.Verify(); int steps = 10000; Database database;
    Need(sqlite3_open_v2("/main", &database.value, SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOMUTEX, image.name.c_str()) == SQLITE_OK);
    auto* db = database.value; sqlite3_limit(db, SQLITE_LIMIT_LENGTH, gbrowser::kBackupPayloadLimit);
    sqlite3_limit(db, SQLITE_LIMIT_SQL_LENGTH, 16384); sqlite3_limit(db, SQLITE_LIMIT_COLUMN, 64);
    sqlite3_limit(db, SQLITE_LIMIT_EXPR_DEPTH, 32); sqlite3_limit(db, SQLITE_LIMIT_ATTACHED, 0);
    sqlite3_limit(db, SQLITE_LIMIT_COMPOUND_SELECT, 16); sqlite3_limit(db, SQLITE_LIMIT_VDBE_OP, 100000);
    Need(sqlite3_db_config(db, SQLITE_DBCONFIG_DEFENSIVE, 1, nullptr) == SQLITE_OK &&
        sqlite3_db_config(db, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, nullptr) == SQLITE_OK &&
        sqlite3_db_config(db, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, nullptr) == SQLITE_OK);
    sqlite3_progress_handler(db, 1000, [](void* counter) -> int { return --*static_cast<int*>(counter) <= 0; }, &steps);
    Execute(db, "PRAGMA locking_mode=EXCLUSIVE; PRAGMA temp_store=MEMORY; PRAGMA query_only=ON");
    { Statement check; Need(sqlite3_prepare_v2(db, "PRAGMA integrity_check", -1, &check.value, nullptr) == SQLITE_OK);
      Need(sqlite3_step(check.value) == SQLITE_ROW && sqlite3_column_type(check.value, 0) == SQLITE_TEXT &&
          sqlite3_column_bytes(check.value, 0) == 2 && !memcmp(sqlite3_column_text(check.value, 0), "ok", 2) && sqlite3_step(check.value) == SQLITE_DONE); }
    Need(sqlite3_set_authorizer(db, [](void*, int action, const char*, const char*, const char*, const char*) {
      return action == SQLITE_SELECT || action == SQLITE_READ ? SQLITE_OK : SQLITE_DENY;
    }, nullptr) == SQLITE_OK);
    Statement statement; const char* tail = nullptr;
    Need(sqlite3_prepare_v2(db, sql.data(), static_cast<int>(sql.size()), &statement.value, &tail) == SQLITE_OK && statement.value && sqlite3_stmt_readonly(statement.value));
    Need(tail >= sql.data() && tail <= sql.data() + sql.size());
    Need(std::string_view(tail, sql.data() + sql.size() - tail).find_first_not_of(" \t\r\n") == std::string_view::npos);
    const auto columns = sqlite3_column_count(statement.value); Need(columns > 0 && columns <= 64);
    if (inspect_columns) {
      std::vector<std::string_view> names; names.reserve(columns);
      for (int column = 0; column < columns; ++column) {
        const auto* name = sqlite3_column_name(statement.value, column); Need(name && strlen(name) <= 16384); names.emplace_back(name);
      }
      inspect_columns(names);
    }
    size_t rows = 0, total = 0; int result;
    while ((result = sqlite3_step(statement.value)) == SQLITE_ROW) {
      Need(++rows <= 65536); std::vector<ClosedSqliteCell> values; values.reserve(columns);
      for (int column = 0; column < columns; ++column) {
        ClosedSqliteCell cell{ClosedSqliteCell::Type::Null}; const int type = sqlite3_column_type(statement.value, column);
        size_t size = 0;
        if (type == SQLITE_INTEGER) { cell.type = ClosedSqliteCell::Type::Integer; cell.integer = sqlite3_column_int64(statement.value, column); size = 8; }
        else if (type == SQLITE_FLOAT) { cell.type = ClosedSqliteCell::Type::Real; cell.real = sqlite3_column_double(statement.value, column); size = 8; }
        else if (type == SQLITE_TEXT || type == SQLITE_BLOB) {
          cell.type = type == SQLITE_TEXT ? ClosedSqliteCell::Type::Text : ClosedSqliteCell::Type::Blob;
          const auto* data = type == SQLITE_TEXT ? sqlite3_column_text(statement.value, column) : static_cast<const unsigned char*>(sqlite3_column_blob(statement.value, column));
          size = sqlite3_column_bytes(statement.value, column); Need(!size || data);
          cell.bytes = std::string_view(size ? reinterpret_cast<const char*>(data) : "", size);
        } else Need(type == SQLITE_NULL);
        Need(sqlite3_errcode(db) != SQLITE_NOMEM && size <= gbrowser::kBackupPayloadLimit - total); total += size; values.push_back(cell);
      }
      consume(values);
    }
    Need(result == SQLITE_DONE);
    const int finalized = sqlite3_finalize(statement.value); statement.value = nullptr; Need(finalized == SQLITE_OK);
    Need(sqlite3_close(db) == SQLITE_OK); database.value = nullptr;
    Need(!image.write_attempted); state.Verify();
  } catch (...) { platform_->failed = true; throw; }
}
}
