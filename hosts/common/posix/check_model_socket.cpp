#include "model_socket.h"
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace {
void Check(bool value) { if (!value) throw std::runtime_error("Model socket fixture failed"); }
}
int main() {
  try {
    std::string name;
    {
      starryfish::posix::ModelSocket server;
      name = server.Path();
      struct stat info{};
      Check(!lstat(name.c_str(), &info) && S_ISSOCK(info.st_mode) && (info.st_mode & 0777)==0600);
      sockaddr_un address{};
      address.sun_family = AF_UNIX;
      std::memcpy(address.sun_path,name.c_str(),name.size()+1);
      for (int i=0; i<3; ++i) {
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        Check(fd >= 0 && !connect(fd,reinterpret_cast<sockaddr*>(&address),sizeof(address)));
        Check(write(fd,"FR",2)==2 && !server.Poll());
        Check(write(fd,"AME\n",4)==4 && server.Poll()=="FRAME" && server.Waiting());
        if (i == 1) { close(fd); Check(!server.Poll() && !server.Waiting()); continue; }
        server.Reply("OK"); Check(!server.Poll());
        char bytes[3]{};
        Check(recv(fd,bytes,3,MSG_DONTWAIT)==2 && std::string(bytes)=="OK");
        close(fd);
      }
    }
    Check(access(name.c_str(), F_OK) != 0);
    std::cout << "PASS local model transport\n";
    return 0;
  } catch (...) { return 1; }
}
