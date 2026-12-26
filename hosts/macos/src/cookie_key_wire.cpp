#include "cookie_key_wire.h"
#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace starryfish::mac::cookie_key {
bool Configure(int fd) {
  const auto flags=fcntl(fd,F_GETFL); const int yes=1;
  return flags>=0 && !fcntl(fd,F_SETFL,flags|O_NONBLOCK) && !fcntl(fd,F_SETFD,FD_CLOEXEC) &&
      !setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&yes,sizeof(yes));
}
bool Transfer(int fd, void* bytes, size_t size, bool writing, Deadline deadline) {
  auto* cursor=static_cast<unsigned char*>(bytes);
  while (size) {
    const auto left=std::chrono::ceil<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
    if (left<=0) return false;
    pollfd event{fd,static_cast<short>(writing ? POLLOUT : POLLIN),0};
    const auto ready=poll(&event,1,static_cast<int>(left));
    if (ready<0 && errno==EINTR) continue;
    if (ready<=0 || (event.revents&(POLLERR|POLLNVAL))) return false;
    const auto count=writing ? write(fd,cursor,size) : read(fd,cursor,size);
    if (count<0 && (errno==EINTR || errno==EAGAIN)) continue;
    if (count<=0) return false;
    cursor+=count; size-=count;
  }
  return true;
}
bool ParentSocket(int fd, pid_t parent) {
  uid_t uid=0; gid_t gid=0; pid_t pid=0; int type=0; socklen_t size=sizeof(type);
  if (parent<=1 || getppid()!=parent || getsockopt(fd,SOL_SOCKET,SO_TYPE,&type,&size) || type!=SOCK_STREAM) return false;
  sockaddr_un address{}; size=sizeof(address);
  if (getsockname(fd,reinterpret_cast<sockaddr*>(&address),&size) || address.sun_family!=AF_UNIX ||
      getpeereid(fd,&uid,&gid) || uid!=geteuid()) return false;
  size=sizeof(pid);
  return !getsockopt(fd,SOL_LOCAL,LOCAL_PEERPID,&pid,&size) && size==sizeof(pid) && pid==parent;
}
int RunWorker(const std::function<bool(pid_t)>& authorize_parent, const std::function<CookieKeyResult()>& lookup) {
  try {
    constexpr int socket=3; const auto parent=getppid();
    rlimit core{0,0}; if (setrlimit(RLIMIT_CORE,&core) || !ParentSocket(socket,parent) || !Configure(socket)) return 2;
    const auto deadline=Until(); std::array<char,sizeof(kRequest)-1> request{};
    if (!Transfer(socket,request.data(),request.size(),false,deadline) || std::memcmp(request.data(),kRequest,request.size())) return 2;
    CookieKeyResult result;
    if (authorize_parent && authorize_parent(parent) && getppid()==parent && lookup) result=lookup();
    const auto length=result.password ? result.password->bytes().size() : 0;
    if (static_cast<unsigned>(result.status)>static_cast<unsigned>(CookieKeyStatus::Unavailable) ||
        (result.status==CookieKeyStatus::Available ? !length || length>1024 : length!=0)) return 2;
    unsigned char header[]{1,static_cast<unsigned char>(result.status),static_cast<unsigned char>(length>>8),static_cast<unsigned char>(length)};
    if (!Transfer(socket,header,sizeof(header),true,deadline)) return 2;
    if (length && !Transfer(socket,const_cast<uint8_t*>(result.password->bytes().data()),length,true,deadline)) return 2;
    return 0;
  } catch (...) { return 2; }
}
}
