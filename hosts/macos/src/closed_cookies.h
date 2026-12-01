#pragma once
#include "backup.h"
#include "closed_sqlite.h"
#include <string>

namespace starryfish::mac {
class PrivateDirectory;
// Logical schema-24 storage fields, not engine-canonical cookies or an origin
// authorization. Preserve partition/ancestor/source identity and exact bytes.
struct ClosedCookie {
  gbrowser::SensitiveBytes domain, top_frame_site, name, value, path;
  int64_t creation_utc, expires_utc, last_access_utc, last_update_utc;
  bool secure, http_only, persistent, has_cross_site_ancestor;
  int priority, same_site, source_scheme, source_port, source_type;
};
// Trusted native decryptor only, never supplied by a backup. Returns the raw
// OSCrypt plaintext (domain SHA256 prefix followed by the cookie value), with
// its own bounded/wiped buffers. This reader verifies that prefix itself.
using DecryptStoredCookie = std::function<gbrowser::SensitiveBytes(std::string_view)>;
// No Keychain I/O or CEF startup here. false omits ALL Cookie rows and never
// calls decrypt; this is only Cookie projection, not all-profile credential
// classification. true refuses undecipherable/conflicting rows. Requires the
// same independent host shutdown and catalogue guard as ClosedSqlite.
// Does not grant a BackupAdapter, restore, or whole-profile capture capability.
std::vector<ClosedCookie> ReadClosedCookies(const ClosedSqlite& database,
    bool include_login, const DecryptStoredCookie& decrypt = {});
// Internal reconstruction, not profile publication. The trusted encryptor
// receives domain SHA256 + value and returns target-platform ciphertext; the
// matching decryptor must roundtrip it before any target I/O. No Keychain I/O
// is supplied here. The parent is a trusted fresh, unpublished browser stage.
// Creates only a new private file, never opens a disk SQLite DB for writing,
// rejects existing main/sidecars, and independently compares logical readback.
// Failure after creation is Unknown and retains evidence. after_persisted is
// a synchronous trusted crash/checkpoint hook after the file is closed/fsynced.
using EncryptStoredCookie = std::function<gbrowser::SensitiveBytes(std::string_view)>;
void WriteNewCookieStore(const PrivateDirectory& parent, const std::string& leaf,
    const std::vector<ClosedCookie>& cookies, const EncryptStoredCookie& encrypt,
    const DecryptStoredCookie& decrypt, const std::function<void()>& after_persisted = {});
}
