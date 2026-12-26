#pragma once
#include "backup.h"
#include <filesystem>

namespace starryfish::mac {
class PrivateDirectory;
class ClosedLevelDb;
// A single closed Chromium extension local/sync LevelDB, not a profile lease.
// Caller must separately hold whole-profile quiescence through all source reads.
// Use a dedicated reader process with no live source DB handles: POSIX record
// locks exclude other processes, not a database opened in the same process.
// Locks the existing DB, copies bounded regular files into memory, and opens
// only that in-memory image. Does not repair or write the source directory.
// Returns strict JSON with original key/value types, including unknown keys.
gbrowser::SensitiveBytes ReadClosedExtensionStore(const std::filesystem::path& directory);
gbrowser::SensitiveBytes ReadClosedExtensionStore(const ClosedLevelDb& store);
// Trusted single-store primitive, not a source schema/credential projection or
// full-profile restore capability. Creates only a NEW private child DB, keeps
// original JSON value tokens and UTF-8 keys, then verifies every logical row.
// No CEF/worker startup, existing destination overwrite or failure cleanup.
void WriteNewExtensionStore(const PrivateDirectory& parent, const std::string& leaf,
    const gbrowser::SensitiveBytes& logical_object);
}
