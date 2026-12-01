#include "backup_profile.h"
#include "profile_text.h"

namespace starryfish::mac {
gbrowser::Profile PublishBackupImport(gbrowser::PreparedBackupImport& prepared, ProfileStore& store,
    const std::vector<gbrowser::BackupRestoreAdapter>& adapters,
    const std::optional<std::wstring>& target_name) {
  return prepared.Publish(gbrowser::BackupProfilePublisher{[&store](const std::wstring& name,
      const std::function<void(gbrowser::NewProfileStage&)>& prepare,
      const std::function<bool(const gbrowser::NewProfileStage&)>& verify) {
    const auto id = store.CreatePrepared(gbrowser::WideToUtf8(name), prepare, verify);
    return gbrowser::Profile{id, name};
  }}, adapters, target_name);
}
}
