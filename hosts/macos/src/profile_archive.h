#pragma once
#include "backup.h"

namespace gbrowser {
BackupBytes SealProfile(const SensitiveBytes& data, const SensitiveBytes& password);
SensitiveBytes OpenProfilePacket(const BackupBytes& packet, const SensitiveBytes& password);
void WriteProfileArchive(const std::filesystem::path& target, const SensitiveBytes& data,
                         const SensitiveBytes& password);
SensitiveBytes ReadProfileArchive(const std::filesystem::path& source, const SensitiveBytes& password);
}
