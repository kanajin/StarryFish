#include "backup_restore.h"
#include "core.h"

namespace gbrowser {
Profile PreparedBackupImport::Publish(ProfileStore& store,
    const std::vector<BackupRestoreAdapter>& adapters, const std::optional<std::wstring>& name) {
  return Publish(BackupProfilePublisher{[&store](const std::wstring& target,
      const std::function<void(NewProfileStage&)>& prepare,
      const std::function<bool(const NewProfileStage&)>& verify) {
    return store.CreatePrepared(target, prepare, verify);
  }}, adapters, name);
}
Profile RestoreBackupAsNewProfile(ProfileStore& store, const std::filesystem::path& source,
    const SensitiveBytes& password, const BackupPlan& plan,
    const std::vector<BackupRestoreAdapter>& adapters) {
  auto prepared = PrepareBackupImport(source, password, plan, adapters);
  return prepared.Publish(store, adapters);
}
}
