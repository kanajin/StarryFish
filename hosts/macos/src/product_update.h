#pragma once
#include "helper_download.h"
#include <filesystem>
#include <memory>

namespace starryfish::mac {
class PreparedUpdate;
std::string InstalledPreview();
bool CanUpdate(const MacPreview& preview);
std::shared_ptr<PreparedUpdate> PrepareUpdate(const MacPreview& preview);
bool InstallAndReopen(const std::shared_ptr<PreparedUpdate>& update);
// Also exercised with two empty synthetic bundles. Both names must still
// identify the directories opened before verification, on the same volume.
bool SwapDirectories(int installed_parent, int staged_parent, int installed, int staged);
}
