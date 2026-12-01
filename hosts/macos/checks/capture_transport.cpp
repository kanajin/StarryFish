#include "capture_transport.h"
#include <chrono>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
namespace {
void Check(bool value,const char* message) {if(!value) throw std::runtime_error(message);}
std::string Path(pid_t pid) {return "/private/tmp/starryfish-capture-"+std::to_string(geteuid())+"/browser-"+std::to_string(pid)+".sock";}
struct Socket {
  int fd=socket(AF_UNIX,SOCK_STREAM,0);
  ~Socket(){if(fd>=0) close(fd);}
};
sockaddr_un Address(const std::string& path) {
  sockaddr_un address{};address.sun_family=AF_UNIX;address.sun_len=sizeof(address);
  Check(path.size()<sizeof(address.sun_path),"test socket path too long");
  std::memcpy(address.sun_path,path.c_str(),path.size()+1);return address;
}
void Contract() {
  using namespace starryfish::mac;
  auto server=std::make_unique<CaptureServer>([](const std::string& message) {
    if(message=="throw") throw std::runtime_error("synthetic failure");
    if(message=="large") return std::string(5*1024*1024,'r');
    return message;
  });
  struct stat info{};Check(lstat(Path(getpid()).c_str(),&info)==0 && S_ISSOCK(info.st_mode) &&
      (info.st_mode&0777)==0600 && info.st_uid==geteuid(),"socket permissions mismatch");
  Check(CaptureRequest(getpid(),"synthetic request")=="synthetic request","roundtrip mismatch");
  Check(CaptureRequest(getpid(),"large")==std::string(5*1024*1024,'r'),"partial transfer mismatch");
  Check(CaptureRequest(getpid(),"throw")==R"({"error":"invalid_capture_request"})","handler error escaped");
  bool duplicate=false;try {CaptureServer other([](const auto& value){return value;});} catch(const std::exception&) {duplicate=true;}
  Check(duplicate && CaptureRequest(getpid(),"still owned")=="still owned","duplicate server replaced endpoint");
  for(const auto& message:{std::string{},std::string(65537,'x')}) {
    bool rejected=false;try {CaptureRequest(getpid(),message);} catch(const std::exception&) {rejected=true;}
    Check(rejected,"unbounded request accepted");
  }
  // A valid socket with the wrong process identity must not receive the request.
  const auto alias=Path(getpid()+1000000);
  Check(link(Path(getpid()).c_str(),alias.c_str())==0,"identity fixture link failed");
  bool mismatch=false;
  try {CaptureRequest(getpid()+1000000,"must not be sent");}
  catch(const std::runtime_error& e) {mismatch=std::string(e.what())=="browser_capture_endpoint_identity_mismatch";}
  Check(unlink(alias.c_str())==0,"identity fixture cleanup failed");Check(mismatch,"peer PID not checked");
  Socket pending;auto address=Address(Path(getpid()));
  Check(connect(pending.fd,reinterpret_cast<sockaddr*>(&address),sizeof(address))==0,"pending client connect failed");
  const auto before=std::chrono::steady_clock::now();server.reset();
  Check(std::chrono::steady_clock::now()-before<std::chrono::seconds(2),"shutdown blocked on incomplete client");
  Check(lstat(Path(getpid()).c_str(),&info)!=0 && errno==ENOENT,"owned socket not removed");
  // A pre-existing symlink is neither followed nor removed by server setup.
  Check(symlink("/private/tmp/starryfish-synthetic-missing-target",Path(getpid()).c_str())==0,"symlink fixture failed");
  bool refused=false;try {CaptureServer other([](const auto& value){return value;});} catch(const std::exception&) {refused=true;}
  const bool preserved=lstat(Path(getpid()).c_str(),&info)==0 && S_ISLNK(info.st_mode);
  Check(unlink(Path(getpid()).c_str())==0,"symlink fixture cleanup failed");
  Check(refused && preserved,"pre-existing endpoint was changed");
}
}
int main() {
  try {Contract();std::cout<<"PASS capture socket permissions, peer PID, framing, shutdown and exclusive ownership\n";return 0;}
  catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
