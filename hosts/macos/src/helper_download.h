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
HelperSource ResolveHelperSource(HelperRole role,const HelperFetch& fetch);
struct DownloadedHelpers {
  std::array<std::string,2> archives;
  std::string source_record,description;
};
// Same release/snapshot selection rules as the Windows installer. A 404 only
// permits Arcarum's documented snapshot fallback; other failures are terminal.
DownloadedHelpers DownloadLatestHelpers(const HelperFetch& fetch);
DownloadedHelpers DownloadLatestHelpers();
}
