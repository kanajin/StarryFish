#include "cookie_key_wire.h"
#include <array>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <sys/resource.h>
#include <unistd.h>

using namespace starryfish::mac;
namespace {
CookieKeyResult FakePassword() {
  rlimit limit{};
  if (getenv("STARRYFISH_KEY_FIXTURE_SENTINEL") || fcntl(198,F_GETFD)!=-1 || getrlimit(RLIMIT_CORE,&limit) || limit.rlim_cur) _exit(81);
  constexpr char fake[]="synthetic-key\0bytes";
  return {CookieKeyStatus::Available,gbrowser::SensitiveBytes(gbrowser::BackupBytes(fake,fake+sizeof(fake)-1))};
}
}
int main(int argc, char** argv) {
  if (argc!=1 || !cookie_key::ParentSocket(3,getppid())) return 2;
  const auto mode=std::filesystem::path(argv[0]).filename().string();
  if (mode=="badheader" || mode=="extra" || mode=="badexit" || mode=="truncated" || mode=="version" || mode=="hang-after") {
    if (!cookie_key::Configure(3)) return 2;
    const auto deadline=cookie_key::Until(); std::array<char,sizeof(cookie_key::kRequest)-1> request{};
    if (!cookie_key::Transfer(3,request.data(),request.size(),false,deadline)) return 2;
    unsigned char header[]{1,0,0,1};
    if (mode=="badheader") { header[2]=4; header[3]=1; }
    if (mode=="truncated") header[3]=3;
    if (mode=="version") header[0]=2;
    char bytes[]{'x','y'};
    if (!cookie_key::Transfer(3,header,sizeof(header),true,deadline) || !cookie_key::Transfer(3,bytes,mode=="extra" ? 2 : 1,true,deadline)) return 2;
    if (mode=="badexit") return 77;
    if (mode=="hang-after") { close(3); for (;;) pause(); }
    return 0;
  }
  return cookie_key::RunWorker([&](pid_t) { return mode!="denied"; },[&]() -> CookieKeyResult {
    if (mode=="denied") _exit(82);
    if (mode=="hang") for (;;) pause();
    if (mode=="missing") return {CookieKeyStatus::Missing,{}};
    if (mode=="authorization") return {CookieKeyStatus::AuthorizationRequired,{}};
    if (mode=="unavailable") return {};
    if (mode=="empty") return {CookieKeyStatus::Available,gbrowser::SensitiveBytes(gbrowser::BackupBytes())};
    if (mode=="maximum") return {CookieKeyStatus::Available,gbrowser::SensitiveBytes(gbrowser::BackupBytes(1024,0))};
    return FakePassword();
  });
}
