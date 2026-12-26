#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include "component_package.h"
namespace starryfish::mac {
inline constexpr size_t kHelperDownloadLimit=64*1024*1024;
bool HelperDownloadURL(const std::string&);
bool HelperMetadataURL(const std::string&);
bool HelperDownloadRedirect(const std::string& from,const std::string& to);
bool HelperDownloadResponse(int status,int64_t length,const std::string& encoding,size_t limit=kHelperDownloadLimit);
bool HelperDownloadChunk(size_t received,size_t count,size_t limit=kHelperDownloadLimit);
class HelperHttpStatus : public std::runtime_error {
 public:
  explicit HelperHttpStatus(int code):std::runtime_error("Helper HTTP response rejected"),status(code){}
  int status;
};
struct HelperSource {
  std::string repository,kind,tag,commit,url,sha256;
  size_t size=0;
};
using HelperFetch=std::function<std::string(const std::string&,size_t)>;
// Only the official Apple Silicon preview channel. Never substitute a Windows
// installer or use a link supplied in release notes.
struct MacPreview {
  std::string stamp, page, digest;
  size_t size = 0;
};
MacPreview LatestMacPreview(const HelperFetch& fetch);
MacPreview LatestMacPreview();
// A private empty file, already opened for exclusive creation by the updater.
void DownloadPreview(const MacPreview& preview, int fd);
HelperSource ResolveHelperSource(HelperRole role,const HelperFetch& fetch);
struct DownloadedHelpers {
  std::array<std::string,2> archives;
  std::string source_record,description;
};
// Same release/snapshot selection rules as the Windows installer. A 404 only
// permits Arcarum's documented snapshot fallback; other failures are terminal.
// With an installed Tarou version, request only Tarou and skip downloading
// when the release is not newer. An empty first archive means no update.
DownloadedHelpers DownloadLatestHelpers(const HelperFetch& fetch, const std::string& installed_tarou = {});
DownloadedHelpers DownloadLatestHelpers(const std::string& installed_tarou = {});
}
