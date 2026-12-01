#pragma once
#include <filesystem>
#include <map>
#include <string>

namespace starryfish::mac {
enum class HelperRole { Tarou, Arcarum };
struct HelperPackage {
  HelperRole role;
  std::string version, archive_sha256, tree_sha256;
  std::map<std::string,std::string> files;
  std::string archive_prefix;
};
// Captures an explicitly selected local ZIP without following links. No file
// extraction, registration, source-authentication or publisher-signature claim.
std::string ReadHelperArchive(const std::filesystem::path& path);
HelperPackage InspectHelperArchive(const std::string& bytes,HelperRole role);
// Used again when reopening an installed tree; expectations are supplied by
// the owning installation transaction, not inferred from extension manifests.
HelperPackage CheckHelperFiles(std::map<std::string,std::string> files,HelperRole role);
std::string HelperDigest(const std::string& bytes);
}
