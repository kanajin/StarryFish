#pragma once
#include <functional>
#include <memory>
#include <string>
#include <sys/types.h>
namespace starryfish::posix {
class CaptureServer {
 public:
  using Handler=std::function<std::string(const std::string&)>;
  explicit CaptureServer(Handler handler);
  ~CaptureServer();
  CaptureServer(const CaptureServer&)=delete;
  CaptureServer& operator=(const CaptureServer&)=delete;
 private:
  struct State;
  std::unique_ptr<State> state_;
};
std::string CaptureRequest(pid_t browser,const std::string& message);
}

#ifdef __APPLE__
namespace starryfish::mac {
using posix::CaptureServer;
using posix::CaptureRequest;
}
#endif
