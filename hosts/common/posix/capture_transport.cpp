#include "capture_transport.h"
#include <array>
#include <cstdlib>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
namespace starryfish::posix {
namespace {
constexpr size_t kMessageLimit=12*1024*1024;
struct Fd {
  int value=-1;
  Fd()=default;
  explicit Fd(int fd):value(fd) {}
  ~Fd(){if(value>=0) close(value);}
  Fd(const Fd&)=delete;
  Fd& operator=(const Fd&)=delete;
};
using Deadline=std::chrono::steady_clock::time_point;
Deadline Until(int seconds=10) {return std::chrono::steady_clock::now()+std::chrono::seconds(seconds);}
bool Wait(int fd,short events,int stop,Deadline deadline) {
  for(;;) {
    const auto left=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
    if(left<=0) return false;
    pollfd items[]={{fd,events,0},{stop,POLLIN,0}};
    const auto result=poll(items,stop>=0?2:1,static_cast<int>(left));
    if(result<0 && errno==EINTR) continue;
    if(result<=0 || (stop>=0 && items[1].revents)) return false;
    return (items[0].revents&events)!=0;
  }
}
bool Transfer(int fd,void* data,size_t size,bool write,int stop,Deadline deadline) {
  auto* bytes=static_cast<unsigned char*>(data);
  while(size) {
    if(!Wait(fd,write?POLLOUT:POLLIN,stop,deadline)) return false;
#ifdef __linux__
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    const auto count=write?send(fd,bytes,size,flags):recv(fd,bytes,size,0);
    if(count<0 && (errno==EINTR || errno==EAGAIN || errno==EWOULDBLOCK)) continue;
    if(count<=0) return false;
    bytes+=count;size-=static_cast<size_t>(count);
  }
  return true;
}
bool Send(int fd,const std::string& message,int stop,Deadline deadline) {
  if(message.empty() || message.size()>kMessageLimit) return false;
  const auto size=static_cast<uint32_t>(message.size());
  std::array<unsigned char,4> length={static_cast<unsigned char>(size),static_cast<unsigned char>(size>>8),static_cast<unsigned char>(size>>16),static_cast<unsigned char>(size>>24)};
  return Transfer(fd,length.data(),length.size(),true,stop,deadline) &&
      Transfer(fd,const_cast<char*>(message.data()),message.size(),true,stop,deadline);
}
bool Receive(int fd,std::string& message,size_t maximum,int stop,Deadline deadline) {
  std::array<unsigned char,4> length{};
  if(!Transfer(fd,length.data(),length.size(),false,stop,deadline)) return false;
  const auto size=static_cast<uint32_t>(length[0])|(static_cast<uint32_t>(length[1])<<8)|
      (static_cast<uint32_t>(length[2])<<16)|(static_cast<uint32_t>(length[3])<<24);
  if(!size || size>maximum) return false;
  message.assign(size,'\0');return Transfer(fd,message.data(),size,false,stop,deadline);
}
std::string Directory() {
#ifdef __linux__
  const auto* root = std::getenv("XDG_RUNTIME_DIR");
  struct stat status{};
  if (!root || root[0] != '/' || lstat(root, &status) != 0 || !S_ISDIR(status.st_mode) ||
      status.st_uid != geteuid() || (status.st_mode & 0777) != 0700 || geteuid() == 0)
    throw std::runtime_error("capture_runtime_directory_unavailable");
  return std::string(root) + "/StarryFish";
#else
  return "/private/tmp/starryfish-capture-"+std::to_string(geteuid());
#endif
}
std::string Filename(pid_t pid) {
  if(pid<=0) throw std::runtime_error("invalid_browser_pid");
  return "browser-"+std::to_string(pid)+".sock";
}
struct Endpoint {
  Fd directory;
  struct stat identity{};
  const std::string path = Directory();
  std::string name;
  sockaddr_un address{};
  Endpoint(pid_t pid,bool create):name(Filename(pid)) {
    if(create && mkdir(path.c_str(),0700)!=0 && errno!=EEXIST) throw std::runtime_error("capture_directory_create_failed");
    directory.value=open(path.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(!create && directory.value<0 && errno==ENOENT) throw std::runtime_error("browser_capture_endpoint_unavailable");
    if(directory.value<0 || fstat(directory.value,&identity)!=0 || !S_ISDIR(identity.st_mode) ||
        identity.st_uid!=geteuid() || (identity.st_mode&0777)!=0700)
      throw std::runtime_error("capture_directory_identity_failed");
    const auto socket=path+"/"+name;
    if(socket.size()>=sizeof(address.sun_path)) throw std::runtime_error("capture_endpoint_path_too_long");
    address.sun_family=AF_UNIX;
#ifdef __APPLE__
    address.sun_len=sizeof(address);
#endif
    std::memcpy(address.sun_path,socket.c_str(),socket.size()+1);
  }
  bool SameDirectory() const {
    struct stat value{};
    return lstat(path.c_str(),&value)==0 && S_ISDIR(value.st_mode) && value.st_dev==identity.st_dev &&
        value.st_ino==identity.st_ino && value.st_uid==geteuid() && (value.st_mode&0777)==0700;
  }
  bool Socket(struct stat& value) const {
    return fstatat(directory.value,name.c_str(),&value,AT_SYMLINK_NOFOLLOW)==0 &&
        S_ISSOCK(value.st_mode) && value.st_uid==geteuid() && (value.st_mode&0777)==0600;
  }
};
bool Configure(int fd) {
#ifdef __APPLE__
  const int yes=1;
  if (setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&yes,sizeof(yes))!=0) return false;
#endif
  const auto flags=fcntl(fd,F_GETFL,0);
  return fd>=0 && flags>=0 && fcntl(fd,F_SETFL,flags|O_NONBLOCK)==0 &&
      fcntl(fd,F_SETFD,FD_CLOEXEC)==0;
}
bool Peer(int fd,pid_t expected=0) {
#ifdef __linux__
  struct ucred credentials{};
  socklen_t length=sizeof(credentials);
  return getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&credentials,&length)==0 && length==sizeof(credentials) &&
      credentials.uid==geteuid() && credentials.pid>0 && (!expected || credentials.pid==expected);
#else
  uid_t uid=0;gid_t gid=0;pid_t pid=0;socklen_t length=sizeof(pid);
  return getpeereid(fd,&uid,&gid)==0 && uid==geteuid() &&
      getsockopt(fd,SOL_LOCAL,LOCAL_PEERPID,&pid,&length)==0 && length==sizeof(pid) && pid>0 && (!expected || pid==expected);
#endif
}
}
struct CaptureServer::State {
  Endpoint endpoint{getpid(),true};
  Fd listener{socket(AF_UNIX,SOCK_STREAM,0)},wake_read,wake_write;
  struct stat socket_identity{};
  Handler handler;
  std::thread worker;
  bool bound=false;
  explicit State(Handler callback):handler(std::move(callback)) {
    try {
      if(!handler || !Configure(listener.value) || !endpoint.SameDirectory()) throw std::runtime_error("capture_socket_failed");
      // A pre-existing name is never removed or adopted, including after a crash.
      if(bind(listener.value,reinterpret_cast<const sockaddr*>(&endpoint.address),sizeof(endpoint.address))!=0)
        throw std::runtime_error("capture_socket_bind_failed");
      bound=true;
      if(fstatat(endpoint.directory.value,endpoint.name.c_str(),&socket_identity,AT_SYMLINK_NOFOLLOW)!=0 ||
          !S_ISSOCK(socket_identity.st_mode) || socket_identity.st_uid!=geteuid() ||
          fchmodat(endpoint.directory.value,endpoint.name.c_str(),0600,AT_SYMLINK_NOFOLLOW)!=0 ||
          !endpoint.SameDirectory()) throw std::runtime_error("capture_socket_identity_failed");
      struct stat verified{};
      if(!endpoint.Socket(verified) || verified.st_ino!=socket_identity.st_ino || verified.st_dev!=socket_identity.st_dev ||
          listen(listener.value,4)!=0) throw std::runtime_error("capture_socket_listen_failed");
      int wake[2];if(pipe(wake)!=0) throw std::runtime_error("capture_stop_pipe_failed");
      wake_read.value=wake[0];wake_write.value=wake[1];
      for(int fd:wake) if(fcntl(fd,F_SETFD,FD_CLOEXEC)!=0 || fcntl(fd,F_SETFL,O_NONBLOCK)!=0) throw std::runtime_error("capture_stop_pipe_failed");
      worker=std::thread([this]{Run();});
    } catch(...) {Cleanup();throw;}
  }
  ~State() {
    const char stop=1;if(wake_write.value>=0) {
      ssize_t written;
      do { written = write(wake_write.value,&stop,1); } while (written < 0 && errno == EINTR);
    }
    if(worker.joinable()) worker.join();
    Cleanup();
  }
  void Cleanup() {
    struct stat current{};
    if(bound && fstatat(endpoint.directory.value,endpoint.name.c_str(),&current,AT_SYMLINK_NOFOLLOW)==0 &&
        S_ISSOCK(current.st_mode) && current.st_dev==socket_identity.st_dev && current.st_ino==socket_identity.st_ino)
      (void)unlinkat(endpoint.directory.value,endpoint.name.c_str(),0);
    bound=false;
  }
  void Run() noexcept {
    try {
      for(;;) {
        pollfd items[]={{listener.value,POLLIN,0},{wake_read.value,POLLIN,0}};
        const auto ready=poll(items,2,-1);
        if(ready<0 && errno==EINTR) continue;
        if(ready<=0 || items[1].revents || (items[0].revents&(POLLERR|POLLHUP|POLLNVAL))) break;
        if(!(items[0].revents&POLLIN)) continue;
        Fd client{accept(listener.value,nullptr,nullptr)};
        if(!Configure(client.value) || !Peer(client.value) || !endpoint.SameDirectory()) continue;
        const auto deadline=Until();std::string request;
        if(!Receive(client.value,request,65536,wake_read.value,deadline)) continue;
        std::string response;
        try {response=handler(request);} catch(...) {response=R"({"error":"invalid_capture_request"})";}
        if(!Send(client.value,response,wake_read.value,deadline)) continue;
        unsigned char acknowledged=0;
        (void)Transfer(client.value,&acknowledged,1,false,wake_read.value,deadline);
      }
    } catch(...) {}
  }
};
CaptureServer::CaptureServer(Handler handler):state_(std::make_unique<State>(std::move(handler))) {}
CaptureServer::~CaptureServer()=default;
std::string CaptureRequest(pid_t browser,const std::string& message) {
  if(message.empty() || message.size()>65536) throw std::runtime_error("invalid_capture_request_size");
  Endpoint endpoint(browser,false);struct stat before{};
  if(!endpoint.SameDirectory() || !endpoint.Socket(before)) throw std::runtime_error("browser_capture_endpoint_unavailable");
  Fd connection{socket(AF_UNIX,SOCK_STREAM,0)};
  if(!Configure(connection.value)) throw std::runtime_error("browser_capture_endpoint_unavailable");
  const auto deadline=Until();
  if(connect(connection.value,reinterpret_cast<const sockaddr*>(&endpoint.address),sizeof(endpoint.address))!=0) {
    if(errno!=EINPROGRESS || !Wait(connection.value,POLLOUT,-1,deadline)) throw std::runtime_error("browser_capture_endpoint_unavailable");
    int error=0;socklen_t length=sizeof(error);
    if(getsockopt(connection.value,SOL_SOCKET,SO_ERROR,&error,&length)!=0 || error) throw std::runtime_error("browser_capture_endpoint_unavailable");
  }
  struct stat after{};
  if(!endpoint.SameDirectory() || !endpoint.Socket(after) || before.st_ino!=after.st_ino || before.st_dev!=after.st_dev || !Peer(connection.value,browser))
    throw std::runtime_error("browser_capture_endpoint_identity_mismatch");
  std::string response;
  if(!Send(connection.value,message,-1,deadline) || !Receive(connection.value,response,kMessageLimit,-1,deadline))
    throw std::runtime_error("browser_capture_endpoint_io_failed");
  unsigned char acknowledged=1;
  if(!Transfer(connection.value,&acknowledged,1,true,-1,deadline)) throw std::runtime_error("browser_capture_endpoint_io_failed");
  return response;
}
}
