#include "closed_extension_store.h"
#include "closed_leveldb.h"
#include "backup_crypto.h"
#include "checked_json.h"
#include "local_store.h"
#include <map>
#include <cstring>

namespace starryfish::mac {
namespace {
void Need(bool value) { if (!value) throw StorageFailure(); }
struct Buffer {
  gbrowser::BackupBytes bytes;
  ~Buffer() { if (!bytes.empty()) gbrowser::backup_crypto::Erase(bytes.data(), bytes.size()); }
};
struct Text {
  std::string value;
  ~Text() { if (!value.empty()) gbrowser::backup_crypto::Erase(value.data(), value.size()); }
};
gbrowser::SensitiveBytes Bytes(const char* bytes, size_t size) {
  gbrowser::BackupBytes result(size); if (size) std::memcpy(result.data(), bytes, size);
  return gbrowser::SensitiveBytes(std::move(result));
}
void Append(gbrowser::BackupBytes& out, const char* data, size_t size) {
  Need(size <= gbrowser::kBackupPayloadLimit - out.size()); if (size) out.insert(out.end(), data, data + size);
}
void Byte(gbrowser::BackupBytes& out, char byte) { Append(out, &byte, 1); }
void Key(gbrowser::BackupBytes& out, std::string_view key) {
  Byte(out, '"'); constexpr char hex[] = "0123456789abcdef";
  for (size_t index = 0; index < key.size(); ++index) {
    const auto value = static_cast<unsigned char>(key[index]);
    if (value == '"' || value == '\\') { Byte(out, '\\'); Byte(out, value); }
    else if (value < 32) { const char escape[] = {'\\','u','0','0',hex[value >> 4],hex[value & 15]}; Append(out, escape, 6); }
    else Byte(out, value);
  }
  Byte(out, '"');
}
}
gbrowser::SensitiveBytes ReadClosedExtensionStore(const std::filesystem::path& path) {
  return ReadClosedExtensionStore(ClosedLevelDb(path));
}
gbrowser::SensitiveBytes ReadClosedExtensionStore(const ClosedLevelDb& store) {
  Buffer encoded; auto& out = encoded.bytes;
  out.reserve(gbrowser::kBackupPayloadLimit); Byte(out, '{'); size_t count = 0;
  store.Read([&](std::string_view key, std::string_view value) {
    if (count++) Byte(out, ',');
    Key(out, key); Byte(out, ':'); Append(out, value.data(), value.size());
  });
  Byte(out, '}');
  @autoreleasepool {
    Text text{std::string(out.begin(), out.end())};
    id value = nil;
    try { value = CheckedJson(text.value, gbrowser::kBackupPayloadLimit); }
    catch (const std::exception&) { throw StorageFailure(); }
    Need([value isKindOfClass:[NSDictionary class]] && [value count] == count);
  }
  return gbrowser::SensitiveBytes(std::move(encoded.bytes));
}
void WriteNewExtensionStore(const PrivateDirectory& parent, const std::string& leaf,
    const gbrowser::SensitiveBytes& logical_object) {
  Need(!logical_object.bytes().empty() && logical_object.bytes().size() <= gbrowser::kBackupPayloadLimit);
  std::vector<ClosedLevelDbRow> rows;
  @autoreleasepool {
    Text text{std::string(logical_object.bytes().begin(), logical_object.bytes().end())};
    std::vector<JsonMemberSpan> members;
    try { members = CheckedJsonObjectMembers(text.value, gbrowser::kBackupPayloadLimit); }
    catch (const std::exception&) { throw StorageFailure(); }
    size_t logical = 0; rows.reserve(members.size());
    for (const auto& member : members) {
      auto data = [NSData dataWithBytes:text.value.data() + member.key_begin length:member.key_end - member.key_begin];
      id key = [NSJSONSerialization JSONObjectWithData:data options:NSJSONReadingFragmentsAllowed error:nil];
      Need([key isKindOfClass:[NSString class]]); NSData* utf8 = [key dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO]; Need(utf8);
      const auto size = member.value_end - member.value_begin;
      Need(utf8.length <= gbrowser::kBackupPayloadLimit - logical); logical += utf8.length;
      Need(size <= gbrowser::kBackupPayloadLimit - logical); logical += size;
      rows.push_back({Bytes(static_cast<const char*>(utf8.bytes), utf8.length), Bytes(text.value.data() + member.value_begin, size)});
    }
  }
  const auto destination = WriteNewClosedLevelDb(parent, leaf, rows);
  try {
    std::map<std::string_view, std::string_view> expected;
    for (const auto& row : rows) {
      const auto view = [](const gbrowser::SensitiveBytes& value) { return std::string_view(value.bytes().empty() ? "" : reinterpret_cast<const char*>(value.bytes().data()), value.bytes().size()); };
      Need(expected.emplace(view(row.key), view(row.value)).second);
    }
    ReadClosedLevelDb(destination->path(), [&](std::string_view key, std::string_view value) {
      const auto found = expected.find(key); Need(found != expected.end() && found->second == value); expected.erase(found);
    });
    Need(expected.empty());
  } catch (...) { throw StorageFailure(WriteOutcome::Unknown); }
}
}
