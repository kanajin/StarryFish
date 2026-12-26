#include "cookie_key.h"
#include "cookie_keychain.h"
#include "local_store.h"
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <iostream>
#include <source_location>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace starryfish::mac;
namespace fs=std::filesystem;
namespace {
void Check(bool value,const std::source_location where=std::source_location::current()) { if (!value) throw std::runtime_error("synthetic Cookie key check failed at "+std::to_string(where.line())); }
struct Mock {
  static inline int step=0,queries=0;
  static inline OSStatus set_status=0,get_status=0,query_status=0;
  static inline Boolean allowed=false;
  static inline CFTypeRef value=nullptr;
  static void Reset() { step=queries=0; set_status=get_status=query_status=0; allowed=false; value=nullptr; }
  static OSStatus Set(Boolean state) { Check(!state && step++==0); return set_status; }
  static OSStatus Get(Boolean* state) { Check(step++==1); *state=allowed; return get_status; }
  static OSStatus Query(CFDictionaryRef query,CFTypeRef* result) {
    Check(step++==2); ++queries;
    Check(CFDictionaryGetCount(query)==6 && CFEqual(CFDictionaryGetValue(query,kSecClass),kSecClassGenericPassword) &&
        CFEqual(CFDictionaryGetValue(query,kSecAttrService),CFSTR("Chromium Safe Storage")) &&
        CFEqual(CFDictionaryGetValue(query,kSecAttrAccount),CFSTR("Chromium")) &&
        CFEqual(CFDictionaryGetValue(query,kSecMatchLimit),kSecMatchLimitOne) &&
        CFEqual(CFDictionaryGetValue(query,kSecReturnData),kCFBooleanTrue));
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    Check(CFEqual(CFDictionaryGetValue(query,kSecUseAuthenticationUI),kSecUseAuthenticationUIFail));
#pragma clang diagnostic pop
    if (value) *result=CFRetain(value); return query_status;
  }
};
CookieKeyResult Read() { return cookie_key::ReadNonInteractive({Mock::Set,Mock::Get,Mock::Query}); }
void Backend() {
  for (int kind=0;kind<3;++kind) {
    Mock::Reset(); if (kind==0) Mock::set_status=errSecNotAvailable;
    if (kind==1) Mock::get_status=errSecNotAvailable; if (kind==2) Mock::allowed=true;
    Check(Read().status==CookieKeyStatus::Unavailable && !Mock::queries);
  }
  for (auto status : {errSecItemNotFound,errSecInteractionNotAllowed,errSecAuthFailed,errSecUserCanceled,errSecNotAvailable}) {
    Mock::Reset(); Mock::query_status=status; auto result=Read();
    const auto expected=status==errSecItemNotFound ? CookieKeyStatus::Missing : status==errSecNotAvailable ? CookieKeyStatus::Unavailable : CookieKeyStatus::AuthorizationRequired;
    Check(result.status==expected && !result.password && Mock::queries==1);
  }
  for (size_t size : {0u,1u,1024u,1025u}) {
    Mock::Reset(); gbrowser::BackupBytes bytes(size,'x'); if (size>1) bytes[0]=0;
    auto data=CFDataCreate(nullptr,bytes.data(),bytes.size()); Mock::value=data; auto result=Read(); CFRelease(data);
    Check(size==1 || size==1024 ? result.status==CookieKeyStatus::Available && result.password && result.password->bytes()==bytes : result.status==CookieKeyStatus::Unavailable && !result.password);
  }
  Mock::Reset(); Mock::value=CFSTR("wrong type"); Check(Read().status==CookieKeyStatus::Unavailable);
  Mock::Reset(); Check(Read().status==CookieKeyStatus::Unavailable);
  Check(cookie_key::ReadNonInteractive({}).status==CookieKeyStatus::Unavailable);
}
}
int main(int argc,char** argv) { try {
  if (argc==3 && std::string_view(argv[1])=="--fixture-closed-stdio") {
    const auto worker=fs::path(argv[2]); PrivateDirectory root(worker.parent_path());
    Check(root.path().filename().string().starts_with("sf-cookie-key-") && root.Read("key-fixture")=="StarryFish synthetic Cookie key fixture v1\n" && worker.filename()=="available");
    close(0); close(1); auto result=RequestCookiePassword(worker); return result.status==CookieKeyStatus::Available ? 0 : 1;
  }
  Check(argc==3); Backend(); umask(0077);
  char name[]="/private/tmp/sf-cookie-key-XXXXXX"; const auto temporary=mkdtemp(name); Check(temporary); const fs::path root(temporary);
  struct Cleanup { fs::path root; ~Cleanup() { fs::remove_all(root); } } cleanup{root};
  PrivateDirectory(root).CreateFile("key-fixture","StarryFish synthetic Cookie key fixture v1\n");
  rlimit before{},after{}; Check(!getrlimit(RLIMIT_CORE,&before));
  const auto fd=open("/dev/null",O_RDONLY); Check(fd>=0 && dup2(fd,198)==198); close(fd);
  Check(!setenv("STARRYFISH_KEY_FIXTURE_SENTINEL","synthetic",1));
  for (const std::string mode : {"available","maximum","missing","authorization","unavailable","denied","badheader","extra","badexit","truncated","version","empty","hang","hang-after"}) {
    const auto path=root/mode; fs::copy_file(argv[1],path); fs::permissions(path,fs::perms::owner_all);
    const auto started=std::chrono::steady_clock::now(); auto result=RequestCookiePassword(path);
    auto expected=CookieKeyStatus::Unavailable;
    if (mode=="available" || mode=="maximum") expected=CookieKeyStatus::Available;
    if (mode=="missing") expected=CookieKeyStatus::Missing;
    if (mode=="authorization") expected=CookieKeyStatus::AuthorizationRequired;
    if (mode=="hang" || mode=="hang-after") expected=CookieKeyStatus::TimedOut;
    if (result.status!=expected) std::cerr<<"synthetic key mode "<<mode<<" status="<<static_cast<int>(result.status)<<'\n';
    Check(result.status==expected);
    if (expected==CookieKeyStatus::Available) { constexpr char fake[]="synthetic-key\0bytes"; Check(result.password && result.password->bytes()==(mode=="maximum" ? gbrowser::BackupBytes(1024,0) : gbrowser::BackupBytes(fake,fake+sizeof(fake)-1))); }
    else Check(!result.password);
    Check(std::chrono::steady_clock::now()-started<std::chrono::seconds(15));
    int status=0; Check(waitpid(-1,&status,WNOHANG)==-1 && errno==ECHILD);
  }
  // Signing checks read code identity only; never give the real backend an IPC
  // request in an unattended test, even when rejection is expected.
  Check(!cookie_key::SignedParent(getppid()));
  const auto child=fork(); Check(child>=0);
  if (!child) { execl(argv[2],argv[2],"--invalid",nullptr); _exit(3); }
  int status=0; pid_t waited; do { waited=waitpid(child,&status,0); } while (waited<0 && errno==EINTR);
  Check(waited==child && WIFEXITED(status) && WEXITSTATUS(status)==2);
  const auto executable=fs::canonical(argv[0]).string(), fixture=(root/"available").string();
  const auto low=fork(); Check(low>=0);
  if (!low) { execl(executable.c_str(),executable.c_str(),"--fixture-closed-stdio",fixture.c_str(),nullptr); _exit(3); }
  do { waited=waitpid(low,&status,0); } while (waited<0 && errno==EINTR);
  Check(waited==low && WIFEXITED(status) && WEXITSTATUS(status)==0);
  fs::create_symlink(root/"available",root/"linked"); bool rejected=false;
  try { RequestCookiePassword(root/"linked"); } catch (const StorageFailure&) { rejected=true; } Check(rejected);
  Check(!getrlimit(RLIMIT_CORE,&after) && before.rlim_cur==after.rlim_cur && before.rlim_max==after.rlim_max);
  close(198);
  std::cout<<"PASS fixed read-only Keychain query via stubs, deny-before-query, private exec handoff, identity rejection, malformed records, deadline and exact child reaping; no real password query\n"; return 0;
} catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; } }
