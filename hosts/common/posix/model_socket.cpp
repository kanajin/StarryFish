#include "model_socket.h"
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace starryfish::posix {
namespace {
using Clock = std::chrono::steady_clock;
bool Configure(int fd) {
  if (fd < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) || fcntl(fd, F_SETFL, O_NONBLOCK)) return false;
#ifdef __APPLE__
  const int yes = 1;
  return !setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes));
#else
  return true;
#endif
}
bool SameUser(int fd) {
#ifdef __APPLE__
  uid_t user; gid_t group;
  return !getpeereid(fd, &user, &group) && user == geteuid();
#else
  struct ucred peer{};
  socklen_t length = sizeof(peer);
  return !getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &length) &&
         length == sizeof(peer) && peer.uid == geteuid();
#endif
}
bool Retry() { return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK; }
}
ModelSocket::ModelSocket() {
#ifdef __APPLE__
  const std::string base = "/private/tmp/";
#else
  const std::string base = "/tmp/";
#endif
  auto pattern = base+"sf-model-"+std::to_string(geteuid())+"-"+std::to_string(getpid())+"-XXXXXX";
  if (!mkdtemp(pattern.data())) throw std::runtime_error("Model directory unavailable");
  directory_ = pattern;
  path_ = directory_+"/port";
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
#ifdef __APPLE__
  address.sun_len = sizeof(address);
#endif
  if (path_.size() < sizeof(address.sun_path)) {
    std::memcpy(address.sun_path, path_.c_str(), path_.size()+1);
    listener_ = socket(AF_UNIX, SOCK_STREAM, 0);
    if (Configure(listener_) && !bind(listener_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) &&
        !chmod(path_.c_str(), 0600) && !listen(listener_, 2)) return;
  }
  Close();
  throw std::runtime_error("Model socket unavailable");
}
ModelSocket::~ModelSocket() { Close(); }
void ModelSocket::Close() {
  Drop();
  if (listener_ >= 0) close(listener_);
  unlink(path_.c_str());
  rmdir(directory_.c_str());
}
void ModelSocket::Drop() {
  if (client_ >= 0) close(client_);
  client_ = -1; request_.clear(); output_.clear(); offset_ = 0; awaiting_ = false;
}
void ModelSocket::Reply(std::string response) {
  if (!awaiting_) return;
  awaiting_ = false;
  output_ = response.empty() || response.size() > 24*1024*1024 ? "ERROR" : std::move(response);
}
std::optional<std::string> ModelSocket::Poll() {
  if (client_ < 0) {
    client_ = accept(listener_, nullptr, nullptr);
    if (client_ < 0) return {};
    if (!Configure(client_) || !SameUser(client_)) { Drop(); return {}; }
    deadline_ = Clock::now()+std::chrono::seconds(1);
  }
  if (Clock::now() >= deadline_) { Drop(); return {}; }
  if (!output_.empty()) {
    for (int i=0; i<8; ++i) {
#ifdef __APPLE__
      constexpr int flags = 0;
#else
      constexpr int flags = MSG_NOSIGNAL;
#endif
      const auto count = send(client_, output_.data()+offset_, output_.size()-offset_, flags);
      if (count < 0 && Retry()) break;
      if (count <= 0 || (offset_ += static_cast<size_t>(count)) == output_.size()) { Drop(); break; }
    }
    return {};
  }
  char buffer[96];
  const auto count = recv(client_, buffer, sizeof(buffer), 0);
  if (count < 0 && Retry()) return {};
  if (count <= 0 || awaiting_ || request_.size()+size_t(count) > sizeof(buffer)) { Drop(); return {}; }
  request_.append(buffer, size_t(count));
  const auto end = request_.find('\n');
  if (end == std::string::npos) return {};
  if (end+1 != request_.size()) { Drop(); return {}; }
  awaiting_ = true;
  deadline_ = Clock::now()+std::chrono::seconds(7);
  return request_.substr(0,end);
}
}
