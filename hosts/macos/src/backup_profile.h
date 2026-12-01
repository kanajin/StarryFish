#pragma once
#include "backup_restore.h"
#include "local_store.h"

namespace starryfish::mac {
// Explicit confirmation calls this once with CURRENT trusted restore adapters.
// Name conversion does not bypass the Mac catalogue's own name restrictions.
gbrowser::Profile PublishBackupImport(gbrowser::PreparedBackupImport& prepared, ProfileStore& store,
    const std::vector<gbrowser::BackupRestoreAdapter>& adapters,
    const std::optional<std::wstring>& target_name = std::nullopt);
}
