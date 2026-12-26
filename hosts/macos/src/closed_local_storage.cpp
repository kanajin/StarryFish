#include "closed_local_storage.h"
#include "closed_leveldb.h"
#include "local_store.h"
#include <algorithm>
#include <map>
#include <set>
#include <chrono>
#include <string_view>

namespace starryfish::mac {
namespace {
void Need(bool value) { if (!value) throw StorageFailure(); }
void StorageKey(std::string_view key) {
  Need(!key.empty() && key.size() <= 4096 && std::all_of(key.begin(), key.end(), [](unsigned char c) { return c >= 33 && c <= 126; }));
}
gbrowser::SensitiveBytes Bytes(std::string_view prefix, const gbrowser::BackupBytes& suffix = {}) {
  Need(prefix.size() <= gbrowser::kBackupPayloadLimit && suffix.size() <= gbrowser::kBackupPayloadLimit - prefix.size());
  gbrowser::BackupBytes bytes(prefix.size() + suffix.size());
  std::copy(prefix.begin(), prefix.end(), bytes.begin()); std::copy(suffix.begin(), suffix.end(), bytes.begin() + prefix.size());
  return gbrowser::SensitiveBytes(std::move(bytes));
}
gbrowser::SensitiveBytes EncodedString(const gbrowser::SensitiveBytes& input, std::string_view prefix = {}) {
  const auto& data = input.bytes(); Need(data.size() % 2 == 0);
  bool latin1 = true; for (size_t i = 1; i < data.size(); i += 2) latin1 &= data[i] == 0;
  const size_t size = data.size() / (latin1 ? 2 : 1);
  Need(prefix.size() < gbrowser::kBackupPayloadLimit && size <= gbrowser::kBackupPayloadLimit - prefix.size() - 1);
  gbrowser::BackupBytes encoded(prefix.size() + size + 1); std::copy(prefix.begin(), prefix.end(), encoded.begin()); encoded[prefix.size()] = latin1 ? 1 : 0;
  for (size_t i = 0; i < size; ++i) encoded[prefix.size() + 1 + i] = data[i * (latin1 ? 2 : 1)];
  return gbrowser::SensitiveBytes(std::move(encoded));
}
void Number(std::string& bytes, uint64_t value) {
  while (value >= 128) { bytes += char((value & 127) | 128); value >>= 7; } bytes += char(value);
}
uint64_t Varint(std::string_view bytes, size_t& at) {
  uint64_t value = 0;
  for (unsigned shift = 0; shift < 64; shift += 7) {
    Need(at < bytes.size()); const auto byte = static_cast<uint8_t>(bytes[at++]);
    Need(shift < 63 || byte <= 1); value |= uint64_t(byte & 127) << shift;
    if (!(byte & 128)) { Need(!shift || byte); return value; }
  }
  throw StorageFailure();
}
void Metadata(std::string_view bytes, bool write) {
  size_t at = 0; unsigned seen = 0;
  while (at < bytes.size()) {
    const auto tag = Varint(bytes, at);
    Need(tag == 8 || (write && tag == 16));
    const unsigned bit = tag == 8 ? 1 : 2; Need(!(seen & bit)); seen |= bit;
    (void)Varint(bytes, at);
  }
  Need(seen == (write ? 3u : 1u));
}
gbrowser::SensitiveBytes String(std::string_view encoded, size_t& remaining) {
  const uint8_t format = encoded.empty() ? 1 : static_cast<uint8_t>(encoded[0]);
  if (!encoded.empty()) encoded.remove_prefix(1);
  Need(format <= 1 && (format || encoded.size() % 2 == 0));
  Need(encoded.size() <= remaining / (format ? 2 : 1));
  const size_t size = encoded.size() * (format ? 2 : 1); remaining -= size;
  gbrowser::BackupBytes bytes(size);
  for (size_t i = 0; i < encoded.size(); ++i) bytes[i * (format ? 2 : 1)] = static_cast<uint8_t>(encoded[i]);
  return gbrowser::SensitiveBytes(std::move(bytes));
}
}
std::vector<ClosedLocalStorageArea> ReadClosedLocalStorage(const std::filesystem::path& path) {
  return ReadClosedLocalStorage(ClosedLevelDb(path));
}
std::vector<ClosedLocalStorageArea> ReadClosedLocalStorage(const ClosedLevelDb& store) {
  struct Area { ClosedLocalStorageArea data; bool write = false, access = false; };
  std::map<std::string, Area> areas;
  size_t remaining = gbrowser::kBackupPayloadLimit; bool version = false;
  const auto area = [&](std::string_view key) -> Area& {
    StorageKey(key);
    auto found = areas.find(std::string(key));
    if (found != areas.end()) return found->second;
    Need(key.size() <= remaining); remaining -= key.size();
    return areas.emplace(std::string(key), Area{ClosedLocalStorageArea{std::string(key), {}}}).first->second;
  };
  store.Read([&](std::string_view key, std::string_view value) {
    if (key == "VERSION") { Need(!version && value == "1"); version = true; return; }
    const bool write = key.starts_with("META:"), access = key.starts_with("METAACCESS:");
    if (write || access) {
      Metadata(value, write); auto& target = area(key.substr(write ? 5 : 11));
      auto& seen = write ? target.write : target.access; Need(!seen); seen = true; return;
    }
    Need(key.starts_with('_')); const auto separator = key.find('\0', 1);
    Need(separator != key.npos); auto& target = area(key.substr(1, separator - 1));
    auto name = String(key.substr(separator + 1), remaining), data = String(value, remaining);
    target.data.items.push_back({std::move(name), std::move(data)});
  });
  Need(version); std::vector<ClosedLocalStorageArea> result; result.reserve(areas.size());
  for (auto& [_, target] : areas) {
    Need(target.data.items.empty() || target.write);
    auto& items = target.data.items;
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.key_utf16le.bytes() < b.key_utf16le.bytes(); });
    for (size_t i = 1; i < items.size(); ++i) Need(items[i - 1].key_utf16le.bytes() != items[i].key_utf16le.bytes());
    result.push_back(std::move(target.data));
  }
  return result;
}
void WriteNewLocalStorage(const PrivateDirectory& parent, const std::string& leaf,
    const std::vector<ClosedLocalStorageArea>& areas) {
  std::vector<ClosedLevelDbRow> rows; size_t logical = 0;
  const auto add = [&](gbrowser::SensitiveBytes key, gbrowser::SensitiveBytes value) {
    Need(rows.size() < 65536);
    for (const auto size : {key.bytes().size(), value.bytes().size()}) { Need(size <= gbrowser::kBackupPayloadLimit - logical); logical += size; }
    rows.push_back({std::move(key), std::move(value)});
  };
  add(Bytes("VERSION"), Bytes("1"));
  const auto now = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count() + int64_t(11644473600000000);
  Need(now > 0); size_t remaining = gbrowser::kBackupPayloadLimit; std::set<std::string_view> keys;
  for (const auto& area : areas) {
    StorageKey(area.storage_key); Need(keys.insert(area.storage_key).second && area.storage_key.size() <= remaining); remaining -= area.storage_key.size();
    size_t used = 0;
    for (const auto& item : area.items) {
      for (const auto* data : {&item.key_utf16le, &item.value_utf16le}) { const auto size = data->bytes().size(); Need(size % 2 == 0 && size <= remaining); remaining -= size; }
      const auto prefix = '_' + area.storage_key + '\0';
      auto key = EncodedString(item.key_utf16le, prefix), value = EncodedString(item.value_utf16le);
      // Canonical encoding is also required for later Chromium updates to hit
      // the same raw key instead of creating a second decoded logical key.
      used += key.bytes().size() - prefix.size() + value.bytes().size();
      add(std::move(key), std::move(value));
    }
    std::string metadata(1, '\x08'); Number(metadata, now);
    add(Bytes("METAACCESS:" + area.storage_key), Bytes(metadata));
    if (!area.items.empty()) { metadata += '\x10'; Number(metadata, used); add(Bytes("META:" + area.storage_key), Bytes(metadata)); }
  }
  const auto destination = WriteNewClosedLevelDb(parent, leaf, rows);
  try {
    const auto restored = ReadClosedLocalStorage(destination->path()); Need(restored.size() == areas.size());
    std::vector<const ClosedLocalStorageArea*> ordered; for (const auto& area : areas) ordered.push_back(&area);
    std::sort(ordered.begin(), ordered.end(), [](const auto* a, const auto* b) { return a->storage_key < b->storage_key; });
    for (size_t index = 0; index < ordered.size(); ++index) {
      const auto& area = *ordered[index]; const auto& actual = restored[index];
      Need(actual.storage_key == area.storage_key && actual.items.size() == area.items.size());
      std::vector<const ClosedLocalStorageItem*> expected; for (const auto& item : area.items) expected.push_back(&item);
      std::sort(expected.begin(), expected.end(), [](const auto* a, const auto* b) { return a->key_utf16le.bytes() < b->key_utf16le.bytes(); });
      for (size_t i = 0; i < expected.size(); ++i) Need(expected[i]->key_utf16le.bytes() == actual.items[i].key_utf16le.bytes() && expected[i]->value_utf16le.bytes() == actual.items[i].value_utf16le.bytes());
    }
  } catch (...) { throw StorageFailure(WriteOutcome::Unknown); }
}
}
