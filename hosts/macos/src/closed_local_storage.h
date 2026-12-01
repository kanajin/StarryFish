#pragma once
#include "backup.h"
#include <filesystem>
#include <string>
#include <vector>

namespace starryfish::mac {
class PrivateDirectory;
class ClosedLevelDb;
struct ClosedLocalStorageItem {
  // Exact JavaScript UTF-16 code units, little endian, including lone
  // surrogates and NUL. No UTF-8 replacement, JSON parsing or coercion.
  gbrowser::SensitiveBytes key_utf16le, value_utf16le;
};
struct ClosedLocalStorageArea {
  // Preserve the complete serialized StorageKey, including partition identity.
  // It is an opaque inventory identifier, never permission to open an origin.
  std::string storage_key;
  std::vector<ClosedLocalStorageItem> items;
};
// Fixed Chromium localStorage LevelDB schema 1. Not sessionStorage, IndexedDB,
// a credential projection, full profile lease, export or restore adapter.
// Use a dedicated process while the caller holds whole-profile quiescence.
// No CEF/extension startup, source repair, database writes or keychain access.
std::vector<ClosedLocalStorageArea> ReadClosedLocalStorage(const std::filesystem::path& directory);
std::vector<ClosedLocalStorageArea> ReadClosedLocalStorage(const ClosedLevelDb& store);
// Reconstruct logical values into one NEW private child DB without CEF or raw
// database copies. Trusted primitive only: opaque StorageKeys do not authorize
// origins, and no full-profile schema/projection/publication is provided.
void WriteNewLocalStorage(const PrivateDirectory& parent, const std::string& leaf,
    const std::vector<ClosedLocalStorageArea>& areas);
}
