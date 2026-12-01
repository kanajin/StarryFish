#include "cookie_key.h"
#include "cookie_key_wire.h"
#include "backup_crypto.h"
#include "local_store.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/event.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace starryfish::mac {
namespace {
void Need(bool value) { if (!value) throw StorageFailure(); }
struct File { int fd=-1; ~File() { if (fd>=0) close(fd); } };
struct Buffer { gbrowser::BackupBytes bytes; ~Buffer() { if (!bytes.empty()) gbrowser::backup_crypto::Erase(bytes.data(),bytes.size()); } };
struct Actions { posix_spawn_file_actions_t value{}; Actions() { Need(!posix_spawn_file_actions_init(&value)); } ~Actions() { posix_spawn_file_actions_destroy(&value); } };
struct Attributes { posix_spawnattr_t value{}; Attributes() { Need(!posix_spawnattr_init(&value)); } ~Attributes() { posix_spawnattr_destroy(&value); } };
struct Child {
  pid_t pid=0;
  ~Child() {
    if (pid<=0) return; int status=0; pid_t done;
    do { done=waitpid(pid,&status,WNOHANG); } while (done<0 && errno==EINTR);
    if (done==pid || (done<0 && errno==ECHILD)) return;
    kill(pid,SIGKILL); do { done=waitpid(pid,&status,0); } while (done<0 && errno==EINTR);
  }
};
bool Ended(int fd, cookie_key::Deadline deadline) {
  for (;;) {
    const auto left=std::chrono::ceil<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
    if (left<=0) return false;
    pollfd event{fd,POLLIN,0}; const auto result=poll(&event,1,static_cast<int>(left));
    if (result<0 && errno==EINTR) continue;
    if (result<=0 || (event.revents&(POLLERR|POLLNVAL))) return false;
    char extra; const auto size=read(fd,&extra,1);
    if (size<0 && (errno==EINTR || errno==EAGAIN)) continue;
    return size==0;
  }
}
bool Same(const struct stat& a,const struct stat& b) {
  return a.st_dev==b.st_dev && a.st_ino==b.st_ino && a.st_size==b.st_size && a.st_mode==b.st_mode && a.st_uid==b.st_uid && a.st_nlink==b.st_nlink &&
      a.st_mtimespec.tv_sec==b.st_mtimespec.tv_sec && a.st_mtimespec.tv_nsec==b.st_mtimespec.tv_nsec &&
      a.st_ctimespec.tv_sec==b.st_ctimespec.tv_sec && a.st_ctimespec.tv_nsec==b.st_ctimespec.tv_nsec;
}
}
CookieKeyResult RequestCookiePassword(const std::filesystem::path& worker) {
  CookieKeyResult result; const auto deadline=cookie_key::Until();
  Need(worker.is_absolute()); File executable{open(worker.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC)}; struct stat original{};
  Need(executable.fd>=0 && !fstat(executable.fd,&original) && S_ISREG(original.st_mode) && original.st_nlink==1 &&
      (original.st_uid==geteuid() || original.st_uid==0) && !(original.st_mode&022) && (original.st_mode&0111));
  int sockets[2]; Need(!socketpair(AF_UNIX,SOCK_STREAM,0,sockets)); File parent{sockets[0]}, child_socket{sockets[1]};
  Need(cookie_key::Configure(parent.fd) && cookie_key::Configure(child_socket.fd));
  Actions actions; Attributes attributes;
  Need(!(child_socket.fd==3 ? posix_spawn_file_actions_addinherit_np(&actions.value,3) : posix_spawn_file_actions_adddup2(&actions.value,child_socket.fd,3)));
  if (child_socket.fd!=3) Need(!posix_spawn_file_actions_addclose(&actions.value,child_socket.fd));
  for (int fd : {0,1,2}) Need(!posix_spawn_file_actions_addopen(&actions.value,fd,"/dev/null",fd ? O_WRONLY : O_RDONLY,0));
  sigset_t empty, defaults; sigemptyset(&empty); sigemptyset(&defaults);
  for (int signal : {SIGPIPE,SIGTERM,SIGINT,SIGHUP,SIGCHLD}) sigaddset(&defaults,signal);
  Need(!posix_spawnattr_setflags(&attributes.value,POSIX_SPAWN_CLOEXEC_DEFAULT|POSIX_SPAWN_SETSIGMASK|POSIX_SPAWN_SETSIGDEF) &&
      !posix_spawnattr_setsigmask(&attributes.value,&empty) && !posix_spawnattr_setsigdefault(&attributes.value,&defaults));
  const auto path=worker.string(); char* arguments[]{const_cast<char*>(path.c_str()),nullptr};
  char locale[]="LC_ALL=C", search[]="PATH=/usr/bin:/bin"; char* environment[]{locale,search,nullptr}; Child child;
  Need(!posix_spawn(&child.pid,path.c_str(),&actions.value,&attributes.value,arguments,environment));
  close(child_socket.fd); child_socket.fd=-1; struct stat after{};
  Need(!lstat(worker.c_str(),&after) && Same(original,after));
  File queue{kqueue()}; Need(queue.fd>=0 && !fcntl(queue.fd,F_SETFD,FD_CLOEXEC));
  struct kevent change{}; EV_SET(&change,child.pid,EVFILT_PROC,EV_ADD|EV_ENABLE|EV_ONESHOT,NOTE_EXIT,0,nullptr);
  if (kevent(queue.fd,&change,1,nullptr,0,nullptr)) return result;
  std::array<char,sizeof(cookie_key::kRequest)-1> request{}; std::copy_n(cookie_key::kRequest,request.size(),request.data());
  std::array<unsigned char,4> header{};
  auto failed=[&] { CookieKeyResult error; if (std::chrono::steady_clock::now()>=deadline) error.status=CookieKeyStatus::TimedOut; return error; };
  if (!cookie_key::Transfer(parent.fd,request.data(),request.size(),true,deadline) ||
      !cookie_key::Transfer(parent.fd,header.data(),header.size(),false,deadline)) return failed();
  const auto status=static_cast<CookieKeyStatus>(header[1]); const size_t size=(header[2]<<8)|header[3];
  if (header[0]!=1 || header[1]>static_cast<unsigned>(CookieKeyStatus::Unavailable) ||
      (status==CookieKeyStatus::Available ? !size || size>1024 : size!=0)) return result;
  Buffer password{gbrowser::BackupBytes(size)};
  if (size && !cookie_key::Transfer(parent.fd,password.bytes.data(),size,false,deadline)) return failed();
  if (!Ended(parent.fd,deadline)) return failed();
  struct kevent event{}; int ready=0;
  for (;;) {
    const auto left=std::chrono::duration_cast<std::chrono::nanoseconds>(deadline-std::chrono::steady_clock::now()).count();
    if (left<=0) return failed(); timespec timeout{left/1000000000,left%1000000000};
    ready=kevent(queue.fd,nullptr,0,&event,1,&timeout); if (ready<0 && errno==EINTR) continue; break;
  }
  if (ready!=1 || (event.flags&EV_ERROR) || !(event.fflags&NOTE_EXIT) || event.ident!=static_cast<uintptr_t>(child.pid)) return failed();
  int exit=0; pid_t waited; do { waited=waitpid(child.pid,&exit,0); } while (waited<0 && errno==EINTR);
  if (waited!=child.pid) return failed(); child.pid=0;
  if (!WIFEXITED(exit) || WEXITSTATUS(exit)!=0) return failed();
  if (size) result.password.emplace(std::move(password.bytes));
  result.status=status; return result;
}
}
