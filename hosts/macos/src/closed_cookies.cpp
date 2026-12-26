#include "closed_cookies.h"
#include "local_store.h"
#include <CommonCrypto/CommonDigest.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <set>
#include <tuple>

namespace starryfish::mac {
namespace {
void Need(bool value) { if (!value) throw StorageFailure(); }
constexpr std::array<std::string_view, 20> kColumns{
  "creation_utc", "host_key", "top_frame_site_key", "name", "value", "encrypted_value", "path", "expires_utc",
  "is_secure", "is_httponly", "last_access_utc", "has_expires", "is_persistent", "priority", "samesite",
  "source_scheme", "source_port", "last_update_utc", "source_type", "has_cross_site_ancestor"
};
template<size_t N> std::array<size_t, N> Columns(const std::vector<std::string_view>& names,
    const std::array<std::string_view, N>& expected) {
  Need(names.size() == N); std::array<size_t, N> result{}; std::set<std::string_view> unique;
  for (size_t i = 0; i < names.size(); ++i) {
    Need(unique.insert(names[i]).second); const auto found = std::find(expected.begin(), expected.end(), names[i]);
    Need(found != expected.end()); result[found - expected.begin()] = i;
  }
  return result;
}
std::string_view Text(const ClosedSqliteCell& cell) { Need(cell.type == ClosedSqliteCell::Type::Text); return cell.bytes; }
int64_t Integer(const ClosedSqliteCell& cell) { Need(cell.type == ClosedSqliteCell::Type::Integer); return cell.integer; }
gbrowser::SensitiveBytes Copy(std::string_view value) { return gbrowser::SensitiveBytes(gbrowser::BackupBytes(value.begin(), value.end())); }
std::string_view View(const gbrowser::SensitiveBytes& value) {
  return {value.bytes().empty() ? "" : reinterpret_cast<const char*>(value.bytes().data()), value.bytes().size()};
}
void Schema(const ClosedSqlite& db) {
  std::set<std::pair<std::string_view, std::string_view>> expected{{"cookies", "table"}, {"meta", "table"}, {"cookies_unique_index", "index"}};
  db.Read("SELECT name,type FROM sqlite_schema", [&](const auto& row) {
    Need(row.size() == 2); const auto name = Text(row[0]), type = Text(row[1]);
    if (name.starts_with("sqlite_")) return;
    Need(expected.erase({name, type}) == 1);
  }); Need(expected.empty());
  std::array<size_t, 2> columns{}; bool version = false, compatible = false, mmap = false;
  db.Read("SELECT * FROM meta", [&](const auto& row) {
    Need(row.size() == 2); const auto key = Text(row[columns[0]]); const auto& value = row[columns[1]];
    if (key == "mmap_status") {
      // MetaTable-owned I/O verification state, not portable Cookie data.
      int64_t status = 0; Need(!mmap);
      if (value.type == ClosedSqliteCell::Type::Integer) status = value.integer;
      else {
        const auto text = Text(value); const auto parsed = std::from_chars(text.data(), text.data() + text.size(), status);
        Need(!text.empty() && parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size());
      }
      Need(status >= -2); mmap = true; return;
    }
    Need(key == "version" || key == "last_compatible_version");
    Need((value.type == ClosedSqliteCell::Type::Integer && value.integer == 24) ||
        (value.type == ClosedSqliteCell::Type::Text && value.bytes == "24"));
    auto& seen = key == "version" ? version : compatible; Need(!seen); seen = true;
  }, [&](const auto& names) { columns = Columns(names, std::array<std::string_view, 2>{"key", "value"}); });
  Need(version && compatible);
}
}
std::vector<ClosedCookie> ReadClosedCookies(const ClosedSqlite& database, bool include_login, const DecryptStoredCookie& decrypt) {
  Schema(database); std::array<size_t, 20> columns{}; std::vector<ClosedCookie> result;
  using Identity = std::tuple<std::string_view, std::string_view, bool, std::string_view, std::string_view, int, int>;
  std::set<Identity> identities; size_t total = 0;
  const auto charge = [&](size_t size) { Need(size <= gbrowser::kBackupPayloadLimit - total); total += size; };
  database.Read("SELECT * FROM cookies ORDER BY host_key,top_frame_site_key,has_cross_site_ancestor,name,path,source_scheme,source_port", [&](const auto& row) {
    Need(row.size() == kColumns.size());
    const auto at = [&](size_t column) -> const ClosedSqliteCell& { return row[columns[column]]; };
    const auto number = [&](size_t column) { return Integer(at(column)); };
    const auto flag = [&](size_t column) { const auto value = number(column); Need(value == 0 || value == 1); return value == 1; };
    const auto enumeration = [&](size_t column, int low, int high) { const auto value = number(column); Need(value >= low && value <= high); return static_cast<int>(value); };
    const auto domain = Text(at(1)), partition = Text(at(2)), name = Text(at(3)), plain = Text(at(4)), path = Text(at(6));
    Need(at(5).type == ClosedSqliteCell::Type::Blob); const auto encrypted = at(5).bytes;
    Need(plain.empty() || encrypted.empty());
    const bool persistent = flag(12); Need(flag(11) == persistent);
    charge(13 * sizeof(int64_t)); for (const auto value : {domain, partition, name, path}) charge(value.size());
    // Keep the full storage identity. No domain/partition canonicalization or
    // implicit normalization of legacy enum values occurs at this layer.
    ClosedCookie cookie{Copy(domain), Copy(partition), Copy(name), Copy({}), Copy(path), number(0), number(7), number(10), number(17),
        flag(8), flag(9), persistent, flag(19), enumeration(13, 0, 2), enumeration(14, -1, 3),
        enumeration(15, 0, 2), enumeration(16, -1, 65535), enumeration(18, 0, 3)};
    if (include_login) {
      if (encrypted.empty()) { charge(plain.size()); cookie.value = Copy(plain); }
      else {
        Need(static_cast<bool>(decrypt)); auto decoded = decrypt(encrypted); const auto& bytes = decoded.bytes();
        Need(bytes.size() >= CC_SHA256_DIGEST_LENGTH && bytes.size() - CC_SHA256_DIGEST_LENGTH <= gbrowser::kBackupPayloadLimit - total);
        std::array<unsigned char, CC_SHA256_DIGEST_LENGTH> digest{}; CC_SHA256(domain.data(), static_cast<CC_LONG>(domain.size()), digest.data());
        unsigned difference = 0; for (size_t i = 0; i < digest.size(); ++i) difference |= digest[i] ^ bytes[i]; Need(!difference);
        const std::string_view value(reinterpret_cast<const char*>(bytes.data() + digest.size()), bytes.size() - digest.size());
        charge(value.size()); cookie.value = Copy(value);
      }
    }
    result.push_back(std::move(cookie)); const auto& stored = result.back();
    Need(identities.emplace(View(stored.domain), View(stored.top_frame_site), stored.has_cross_site_ancestor,
        View(stored.name), View(stored.path), stored.source_scheme, stored.source_port).second);
  }, [&](const auto& names) { columns = Columns(names, kColumns); });
  database.Verify(); if (!include_login) return {}; return result;
}
}
