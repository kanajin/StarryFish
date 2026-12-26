#include "cache_disk.h"
#include "cache_policy.h"
#include "../../../app/checks/cache_record_contract.h"
#include "../../../app/checks/static_cache_contract.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#define SF_FIXTURE_PATH "/private/tmp"
#else
#define SF_FIXTURE_PATH "/tmp"
#endif
using namespace starryfish::posix;
namespace cache=starryfish::posix::cache;
namespace fs=std::filesystem;
void Check(bool value,const char* message) {if(!value) throw std::runtime_error(message);}
template<class F> void Rejected(F action) {bool rejected=false;try {action();} catch(...) {rejected=true;}Check(rejected,"unsafe cache operation accepted");}
struct Temporary {
  fs::path path;
  Temporary() {char name[]=SF_FIXTURE_PATH "/starryfish-cache-XXXXXX";const auto value=mkdtemp(name);Check(value,"temporary cache unavailable");path=value;}
  ~Temporary() {fs::remove_all(path);} // Only this test's fresh generated root.
  std::shared_ptr<PrivateDirectory> Directory(const std::string& name) {return PrivateDirectory::CreateUnder(path,name);}
};
int main() {
  umask(0077);Temporary temp;
  gbrowser::checks::CacheRecordContract(cache::Digest,Check);
  constexpr uint64_t now=1767225600; // Thu, 01 Jan 2026 00:00:00 GMT.
  auto entry=gbrowser::cache::RunContract(now,"Thu, 01 Jan 2026 00:00:00 GMT",AdmitCache,Check);
  const auto url=entry.url;const auto key=cache::Digest(url)+".sfc";auto root=temp.Directory("disk");
  {
    cache::DiskCache disk(root,gbrowser::cache::kDiskLimit,now);
    Rejected([&]{cache::DiskCache duplicate(root);});
    Check(!disk.Lookup(url,now),"cold cache hit");disk.Store(entry,now);
    const auto hit=disk.Lookup(url,now);Check(hit && hit->body=="DATA" && hit->headers==entry.headers,"cache payload changed");
    Check(!disk.Lookup(url+"4",now),"versions merged");
    Check(disk.stats().files==1 && disk.stats().writes==1,"cache inventory wrong");
    struct stat st{};Check(!stat((root->path()/key).c_str(),&st) && (st.st_mode&0777)==0600,"cache file not private");
  }
  {
    cache::DiskCache disk(root,gbrowser::cache::kDiskLimit,now);
    Check(disk.Lookup(url,now).has_value(),"cache not persistent");Check(!disk.Lookup(url,entry.expires),"expired cache returned");
    disk.Store(entry,now);
    {std::fstream file(root->path()/key,std::ios::in|std::ios::out|std::ios::binary);file.seekp(-1,std::ios::end);file.put('X');}
    Check(!disk.Lookup(url,now) && disk.stats().errors>0,"corrupted bytes replayed");disk.Store(entry,now);
    root->CreateFile("user-note.txt","retain");root->CreateFile(std::string(64,'a')+".tmp","partial");disk.Clear();
    Check(disk.stats().files==0 && root->Read("user-note.txt")=="retain" && !root->Read(std::string(64,'a')+".tmp"),"clear scope mismatch");
    disk.Store(entry,now);const auto generation=disk.Lookup(url,now)->generation;disk.Clear();disk.Hit(url,generation,now+10);Check(disk.stats().files==0,"late hit revived clear");
  }
  {
    auto directory=temp.Directory("small");const auto bytes=gbrowser::cache::EncodeRecord(entry,cache::Digest).size();cache::DiskCache disk(directory,bytes+1,now);
    disk.Store(entry,now);auto next=entry;next.url+="4";disk.Store(next,now);
    Check(disk.stats().bytes<=bytes+1 && disk.Lookup(next.url,now) && !disk.Lookup(url,now),"quota eviction failed");
  }
  static_assert(gbrowser::cache::kDiskLimit==10ULL*1024*1024*1024);
  auto idle=temp.Directory("idle");auto week=entry;week.expires=now+gbrowser::cache::kIdleLimit;
  {
    cache::DiskCache disk(idle,gbrowser::cache::kDiskLimit,now);disk.Store(week,now);Check(bool(disk.Lookup(url,now+100)),"idle fixture unavailable");
  }
  {
    cache::DiskCache disk(idle,gbrowser::cache::kDiskLimit,now+gbrowser::cache::kIdleLimit);
    Check(disk.stats().files==1,"idle boundary early");disk.PurgeIdle(now+gbrowser::cache::kIdleLimit+1);Check(disk.stats().files==0,"lookup counted as hit");
    disk.Store(week,now);auto hit=disk.Lookup(url,now);disk.Hit(url,hit->generation+1,now+100);
  }
  {
    cache::DiskCache disk(idle,gbrowser::cache::kDiskLimit,now+gbrowser::cache::kIdleLimit+1);Check(disk.stats().files==0,"wrong generation counted as hit");
    disk.Store(week,now);auto hit=disk.Lookup(url,now);disk.Hit(url,hit->generation,now+100);
  }
  {
    cache::DiskCache disk(idle,gbrowser::cache::kDiskLimit,now+gbrowser::cache::kIdleLimit+1);Check(disk.stats().files==1,"hit timestamp not persistent");
    disk.PurgeIdle(now+gbrowser::cache::kIdleLimit+100);Check(disk.stats().files==1,"hit boundary early");
    disk.PurgeIdle(now+gbrowser::cache::kIdleLimit+101);Check(disk.stats().files==0,"idle hit not removed");
    disk.Store(week,now);const auto generation=disk.Lookup(url,now)->generation;disk.Store(week,now);disk.Hit(url,generation,now+100);
  }
  {
    cache::DiskCache disk(idle,gbrowser::cache::kDiskLimit,now+gbrowser::cache::kIdleLimit+1);Check(disk.stats().files==0,"old hit touched replacement");
    disk.Store(week,now);disk.Hit(url,disk.Lookup(url,now)->generation,now+100);Check(!disk.Lookup(url,week.expires),"hit extended freshness");
    disk.Store(week,now);Check(!disk.Lookup(url,now-1),"clock rollback replayed future entry");
  }
  {
    cache::DiskCache disk(root,gbrowser::cache::kDiskLimit,now);disk.Store(entry,now);
    fs::create_hard_link(root->path()/key,temp.path/"linked");Check(!disk.Lookup(url,now),"hardlink replayed");Rejected([&]{disk.Clear();});
    Check(fs::exists(temp.path/"linked"),"hardlink target deleted");fs::remove(temp.path/"linked");disk.Clear();disk.Store(entry,now);
    fs::rename(root->path()/key,root->path()/"held");root->CreateFile(key,"unrelated replacement");
    Check(!disk.Lookup(url,now),"replacement replayed");Rejected([&]{disk.Clear();});Check(root->Read(key)=="unrelated replacement","replacement deleted");
    fs::remove(root->path()/key);fs::rename(root->path()/"held",root->path()/key);disk.Clear();
    root->CreateFile("outside","retained");fs::create_symlink(root->path()/"outside",root->path()/(std::string(64,'b')+".tmp"));Rejected([&]{disk.Clear();});
    Check(root->Read("outside")=="retained","symlink target changed");fs::remove(root->path()/(std::string(64,'b')+".tmp"));
    fs::rename(root->path()/"cache.lock",root->path()/"old.lock");root->CreateFile("cache.lock","");Rejected([&]{disk.Store(entry,now);});Rejected([&]{disk.Clear();});
  }
  {
    auto directory=temp.Directory("orphan");{cache::DiskCache disk(directory,gbrowser::cache::kDiskLimit,now);}
    directory->CreateFile(std::string(64,'c')+".tmp","partial");cache::DiskCache disk(directory,gbrowser::cache::kDiskLimit,now);
    Check(!directory->Read(std::string(64,'c')+".tmp"),"orphan not removed");
    fs::rename(directory->path(),temp.path/"moved");auto replacement=temp.Directory("orphan");replacement->CreateFile("unrelated","retain");
    Check(!disk.Lookup(url,now),"moved directory used");Rejected([&]{disk.Store(entry,now);});Rejected([&]{disk.Clear();});Check(replacement->Read("unrelated")=="retain","replacement directory changed");
  }
  auto unknown=temp.Directory("unknown");unknown->CreateFile("note","retain");Rejected([&]{cache::DiskCache disk(unknown);});Check(unknown->Read("note")=="retain","unknown directory adopted");
  std::cout<<"PASS cache record, persistent disk, quotas, expiry/clock, acknowledged hits, idle cleanup, corruption, private modes, locks, links, replacement and clear; browser NOT_STARTED\n";
}
