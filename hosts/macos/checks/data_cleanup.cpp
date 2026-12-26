#include "data_cleanup.h"
#include "game_shortcuts.h"
#include "page_settings.h"
#include "fixture_fingerprint.h"
#include "cache_disk.h"
#include "cache_record_model.h"
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <fstream>
#include <source_location>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
using namespace starryfish::mac;
namespace fs=std::filesystem;
std::string Read(const fs::path& path){std::ifstream file(path);return {std::istreambuf_iterator<char>(file),{}};}
void Check(bool value,const std::source_location loc=std::source_location::current()){if(!value){std::cerr<<"data cleanup check failed: "<<loc.line()<<"\n";std::abort();}}
struct Fixture {
  fs::path base;
  std::shared_ptr<PrivateDirectory> root,cache_root;
  std::unique_ptr<ProfileStore> profiles;
  std::unique_ptr<ComponentStore> components;
  Fixture(){
    char name[]="/private/tmp/starryfish-cleanup-check-XXXXXX";auto path=mkdtemp(name);Check(path);base=path;
    root=PrivateDirectory::CreateUnder(base,"application");profiles=std::make_unique<ProfileStore>(root->path());
    components=std::make_unique<ComponentStore>(root);cache_root=PrivateDirectory::CreateUnder(base,"cache");
    {cache::DiskCache cache(cache_root,gbrowser::cache::kDiskLimit,1000);
      gbrowser::cache::Entry entry;entry.url="https://prd-game-a-granbluefantasy.akamaized.net/assets_en/img/test.png";
      entry.body="synthetic image";entry.stored=1000;entry.expires=2000;
      cache.Store(entry,1000);Check(cache.stats().files==1);
    }
    root->CreateFile("display.state","SF-MAC-DISPLAY-1\n1\n");
    Browser()->CreateFile("fake-session","synthetic only");
    PrivateDirectory(base).CreateFile("unrelated","preserve");
  }
  ~Fixture(){fs::remove_all(base);} // Only this test's fresh generated root.
  std::shared_ptr<PrivateDirectory> Browser(){return std::make_shared<PrivateDirectory>(profiles->OpenProfile(profiles->selected())->path()/"Browser");}
  CleanupResult Run(const std::function<void(CleanupPoint)>& hook={}){return CleanupClosedData(root,*profiles,components.get(),cache_root,hook);}
  void Untouched(){Check(root->Read("owner").has_value() && Read(Browser()->path()/"fake-session")=="synthetic only" && cache_root->Read("owner").has_value());}
};
fs::path NewRequest(){
  int pipefd[2];Check(!pipe(pipefd));const auto pid=fork();Check(pid>=0);
  if(!pid){close(pipefd[0]);Fixture f;const auto path=PrepareCleanupRequest(*f.root,*f.cache_root).string();Check(write(pipefd[1],path.data(),path.size())==ssize_t(path.size()));close(pipefd[1]);_exit(0);}
  close(pipefd[1]);std::string path;char buffer[4096];ssize_t count;while((count=read(pipefd[0],buffer,sizeof(buffer)))>0)path.append(buffer,count);close(pipefd[0]);int status;Check(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==0 && !path.empty());return path;
}
int main(){
  umask(0077);
  {
    Fixture f;
    auto profile=f.profiles->OpenProfile(f.profiles->selected());
    PageSettings scripts;
    scripts.Load(profile);
    Check(scripts.state && scripts.Bundle()=="Scripts");
    for (const auto& [bits, name] : std::map<std::string, std::string>{
        {"00", ""}, {"01", "ScriptsTranslation"}, {"10", "ScriptsBookmarks"}, {"11", "Scripts"}}) {
      scripts.Save(*gbrowser::PageFeatures::Decode(bits));
      PageSettings reopened;
      reopened.Load(profile);
      Check(reopened.state && reopened.Bundle()==name && reopened.enabled.Encode()==bits);
    }
    f.root->CreateFile("skill-overlay.state","OFF\n");
    f.root->CreateFile("game-keys.state",gbrowser::characters::Encode(gbrowser::characters::Defaults()));
    Check(f.Run().complete);
  }
  {
    Fixture f;
    auto profile=f.profiles->OpenProfile(f.profiles->selected());
    profile->CreateFile("scripts.state","damaged");
    PageSettings scripts;
    scripts.Load(profile);
    Check(!scripts.state && scripts.Bundle().empty() && profile->Read("scripts.state")=="damaged");
    f.root->CreateFile("game-keys.state","SFKEYS3,0");
    auto result=f.Run();Check(!result.started && !result.complete);f.Untouched();
  }
  {Fixture f;auto r=f.Run();Check(r.complete && r.started && r.remaining.empty() && !fs::exists(f.root->path()) && !fs::exists(f.cache_root->path()));Check(Read(f.base/"unrelated")=="preserve");}
  for(int kind=0;kind<8;++kind){
    Fixture f;auto browser=f.Browser();
    if(kind==0)f.root->CreateFile("unknown","retain");
    if(kind==1)fs::create_symlink(f.base/"unrelated",browser->path()/"link");
    if(kind==2)fs::create_hard_link(f.base/"unrelated",browser->path()/"hardlink");
    if(kind==3)chmod((browser->path()/"fake-session").c_str(),0644);
    if(kind==4)Check(!mkfifo((browser->path()/"pipe").c_str(),0600));
    if(kind==5)f.cache_root->CreateFile(std::string(64,'a')+".sfc","corrupt");
    if(kind==6)f.cache_root->CreateFile("unknown","retain");
    if(kind==7)f.root->CreateFile("skill-overlay.state","ON");
    auto r=f.Run();Check(!r.complete && !r.started);f.Untouched();Check(Read(f.base/"unrelated")=="preserve");
  }
  {Fixture f;auto r=f.Run([&](CleanupPoint p){if(p==CleanupPoint::Prepared)f.Browser()->CreateFile("late","retain");});Check(!r.complete && !r.started);f.Untouched();}
  {Fixture f;auto r=f.Run([&](CleanupPoint p){if(p==CleanupPoint::Prepared){fs::rename(f.root->path(),f.base/"original");auto replacement=PrivateDirectory::CreateUnder(f.base,"application");replacement->CreateFile("foreign","retain");}});Check(!r.complete && !r.started && PrivateDirectory(f.root->path()).Read("foreign")=="retain");}
  {Fixture f;auto other=PrivateDirectory::CreateUnder(f.base,"other");ComponentStore wrong(other);auto r=CleanupClosedData(f.root,*f.profiles,&wrong,f.cache_root);Check(!r.complete && !r.started);f.Untouched();}
  for(auto point:{CleanupPoint::Detached,CleanupPoint::FileRemoved,CleanupPoint::PayloadRemoved}){
    Fixture f;auto r=f.Run([&](CleanupPoint p){if(p==point)throw StorageFailure();});Check(!r.complete && r.started && !r.retained.empty() && fs::is_directory(r.retained) && r.remaining.size()==2 && r.remaining.front()==r.retained);Check(fs::exists(f.cache_root->path()) && Read(f.base/"unrelated")=="preserve");
  }
  for(auto point:{CleanupPoint::Detached,CleanupPoint::FileRemoved,CleanupPoint::PayloadRemoved}){
    Fixture f;const auto pid=fork();Check(pid>=0);
    if(!pid){f.Run([&](CleanupPoint p){if(p==point)_exit(73);});_exit(74);}
    int status;Check(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==73);
    size_t retained=0;for(const auto& entry:fs::directory_iterator(f.base))if(entry.path().filename().string().rfind("StarryFish-cleanup-",0)==0){++retained;Check(fs::is_directory(entry.path()));}
    Check(retained==1 && !fs::exists(f.root->path()) && fs::exists(f.cache_root->path()) && Read(f.base/"unrelated")=="preserve");
    f.components.reset();f.profiles.reset();Check(ResumeCleanup(FindCleanupRemnants(PrivateDirectory(f.base)).front()).complete);
  }
  {Fixture f;int detached=0;auto r=f.Run([&](CleanupPoint p){if(p==CleanupPoint::Detached && ++detached==2)throw StorageFailure();});Check(!r.complete && r.started && r.remaining.size()==1 && r.remaining.front()==r.retained && fs::is_directory(r.retained) && !fs::exists(f.root->path()));}
  for(auto point:{CleanupPoint::Detached,CleanupPoint::FileRemoved,CleanupPoint::PayloadRemoved}){
    Fixture f;auto r=f.Run([&](CleanupPoint p){if(p==point)throw StorageFailure();});Check(!r.complete && r.started);
    f.components.reset();f.profiles.reset();
    Check(FindCleanupRemnants(PrivateDirectory(f.base))==std::vector<fs::path>{r.retained});
    auto resumed=ResumeCleanup(r.retained);Check(resumed.complete && resumed.remaining.empty() && !fs::exists(r.retained));
    Check(fs::exists(f.cache_root->path()) && Read(f.base/"unrelated")=="preserve");
  }
  {Fixture f;auto r=f.Run([&](CleanupPoint p){if(p==CleanupPoint::JournalPrepared)throw StorageFailure();});Check(!r.started && !r.complete && r.remaining.size()==3);f.Untouched();Check(ResumeCleanup(r.retained).complete);f.Untouched();}
  for(int kind=0;kind<8;++kind){
    Fixture f;auto r=f.Run([&](CleanupPoint p){if(p==CleanupPoint::Detached)throw StorageFailure();});f.components.reset();f.profiles.reset();
    PrivateDirectory journal(r.retained);PrivateDirectory data(r.retained/"data");
    if(kind==0)journal.CreateFile("foreign","retain");
    if(kind==1)data.CreateFile("foreign","retain");
    if(kind==2){std::ofstream file(r.retained/"inventory",std::ios::app);file<<"corrupt";}
    if(kind==3){fs::rename(data.path()/"display.state",f.base/"old-state");data.CreateFile("display.state","SF-MAC-DISPLAY-1\n1\n");}
    if(kind==4)fs::create_symlink(f.base/"unrelated",data.path()/"symlink");
    if(kind==5)chmod((r.retained/"inventory").c_str(),0644);
    if(kind==6){std::ofstream file(data.path()/"display.state");file<<"changed";}
    if(kind==7){fs::rename(data.path()/"Profiles",f.base/"old-profiles");data.CreateChild("Profiles");}
    auto resumed=ResumeCleanup(r.retained);Check(!resumed.complete && !resumed.started && fs::exists(r.retained) && Read(f.base/"unrelated")=="preserve");
  }
  {Fixture f;auto r=f.Run([&](CleanupPoint p){if(p==CleanupPoint::Detached){auto busy=ResumeCleanup(FindCleanupRemnants(PrivateDirectory(f.base)).front());Check(!busy.complete && !busy.started);throw StorageFailure();}});f.components.reset();f.profiles.reset();
    auto changed=ResumeCleanup(r.retained,[&](CleanupPoint p){if(p==CleanupPoint::Prepared)PrivateDirectory(r.retained/"data").CreateFile("late","retain");});Check(!changed.complete && !changed.started);
  }
  {Fixture f;auto r=f.Run([&](CleanupPoint p){if(p==CleanupPoint::Detached)throw StorageFailure();});f.components.reset();f.profiles.reset();
    auto interrupted=ResumeCleanup(r.retained,[&](CleanupPoint p){if(p==CleanupPoint::FileRemoved)throw StorageFailure();});Check(interrupted.started && !interrupted.complete);Check(ResumeCleanup(r.retained).complete);
  }
  for(bool posix:{false,true}){
    Fixture f;int ready[2],finish[2];Check(!pipe(ready) && !pipe(finish));const auto pid=fork();Check(pid>=0);
    if(!pid){close(ready[0]);close(finish[1]);int fd=open((f.Browser()->path()/"fake-session").c_str(),O_RDWR);Check(fd>=0);if(posix){struct flock lock{};lock.l_type=F_WRLCK;lock.l_whence=SEEK_SET;Check(!fcntl(fd,F_SETLK,&lock));}else Check(!flock(fd,LOCK_EX|LOCK_NB));Check(write(ready[1],"1",1)==1);char value;Check(read(finish[0],&value,1)==1);_exit(0);}
    close(ready[1]);close(finish[0]);char value;Check(read(ready[0],&value,1)==1);auto r=f.Run();Check(!r.complete && !r.started);f.Untouched();Check(write(finish[1],"1",1)==1);int status;Check(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==0);close(ready[0]);close(finish[1]);
  }
  for(int kind=0;kind<4;++kind){
    int pipefd[2];Check(!pipe(pipefd));const auto pid=fork();Check(pid>=0);
    if(!pid){close(pipefd[0]);Fixture f;const auto request=PrepareCleanupRequest(*f.root,*f.cache_root).string();Check(write(pipefd[1],request.data(),request.size())==ssize_t(request.size()));close(pipefd[1]);if(kind==0)usleep(200000);_exit(0);}
    close(pipefd[1]);std::string request;char buffer[4096];ssize_t count;while((count=read(pipefd[0],buffer,sizeof(buffer)))>0)request.append(buffer,count);close(pipefd[0]);Check(!request.empty());
    const fs::path path(request),base=path.parent_path();const auto root=base/"application",cache_root=base/"cache";
    if(kind){int status;Check(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==0);}
    if(kind==1){fs::rename(root,base/"original");auto replacement=PrivateDirectory::CreateUnder(base,"application");replacement->CreateFile("foreign","retain");}
    if(kind==2){std::ofstream file(path/"request",std::ios::app);file<<"changed";}
    auto result=CompleteCleanupRequest(path,root,kind==3?base/"wrong-cache":cache_root);
    if(!kind){Check(result.complete && !fs::exists(root) && !fs::exists(cache_root) && !fs::exists(path));int status;Check(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==0);Check(!CompleteCleanupRequest(path,root,cache_root).complete);}
    else Check(!result.complete && !result.started && fs::exists(path) && fs::exists(root) && fs::exists(cache_root));
    Check(Read(base/"unrelated")=="preserve");fs::remove_all(base); // Fresh fixture created by this check's child.
  }
  struct Fault {CleanupPoint point;int occurrence;bool after_first_root=false;};
  for(const auto fault:{Fault{CleanupPoint::Prepared,1},Fault{CleanupPoint::JournalPrepared,1},Fault{CleanupPoint::Detached,1},Fault{CleanupPoint::Detached,2},Fault{CleanupPoint::FileRemoved,1},Fault{CleanupPoint::PayloadRemoved,1},Fault{CleanupPoint::RootCommitted,1},Fault{CleanupPoint::FileRemoved,1,true},Fault{CleanupPoint::PayloadRemoved,2},Fault{CleanupPoint::RootCommitted,2},Fault{CleanupPoint::TransactionCommitted,1}}){
    const auto request=NewRequest(),base=request.parent_path(),root=base/"application",cache_root=base/"cache";const auto pid=fork();Check(pid>=0);
    if(!pid){int hits=0,committed=0;CompleteCleanupRequest(request,root,cache_root,[&](CleanupPoint point){if(point==CleanupPoint::RootCommitted)++committed;if(point==fault.point && (!fault.after_first_root || committed) && ++hits==fault.occurrence)_exit(77);});_exit(78);}
    int status;Check(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==77);
    const bool new_root=!fs::exists(root),new_cache=!fs::exists(cache_root);
    if(new_root)PrivateDirectory::CreateUnder(base,"application")->CreateFile("new-data","new unrelated application data");
    if(new_cache)PrivateDirectory::CreateUnder(base,"cache")->CreateFile("new-data","new unrelated cache data");
    const auto result=CompleteCleanupRequest(request,root,cache_root);Check(result.complete && result.request_verified && result.remaining.empty() && !fs::exists(request));
    Check(new_root?Read(root/"new-data")=="new unrelated application data":!fs::exists(root));
    Check(new_cache?Read(cache_root/"new-data")=="new unrelated cache data":!fs::exists(cache_root));
    Check(FindCleanupRemnants(PrivateDirectory(base)).empty() && Read(base/"unrelated")=="preserve");fs::remove_all(base); // Fresh child fixture only.
  }
  for(int kind=0;kind<5;++kind){
    const auto request=NewRequest(),base=request.parent_path(),root=base/"application",cache_root=base/"cache";
    auto paused=CompleteCleanupRequest(request,root,cache_root,[&](CleanupPoint point){if(point==CleanupPoint::JournalPrepared)throw StorageFailure();});Check(!paused.complete && !paused.started);
    if(kind==0){std::ofstream file(request/"transaction",std::ios::app);file<<"corrupt";}
    if(kind==1)PrivateDirectory(cache_root).CreateFile("foreign","retain");
    if(kind==2)PrivateDirectory(root).CreateFile("foreign","retain");
    if(kind==3){for(const auto& entry:fs::directory_iterator(base))if(entry.path().filename().string().rfind("StarryFish-cleanup-",0)==0 && !IsCleanupRequest(entry.path())){const auto old=entry.path().string()+"-held";fs::rename(entry.path(),old);PrivateDirectory::CreateUnder(base,entry.path().filename().string())->CreateFile("foreign","retain");break;}}
    if(kind==4){std::ofstream file(request/"root0.detached");file<<"forged";chmod((request/"root0.detached").c_str(),0600);}
    auto result=CompleteCleanupRequest(request,root,cache_root);Check(!result.complete && !result.started && fs::exists(root) && fs::exists(cache_root) && fs::exists(request));fs::remove_all(base);
  }
  {const auto request=NewRequest(),base=request.parent_path(),root=base/"application",cache_root=base/"cache";
    auto result=CompleteCleanupRequest(request,root,cache_root,[](CleanupPoint point){if(point==CleanupPoint::TransactionCommitted)throw StorageFailure();});Check(!result.complete && result.started);
    {std::ofstream file(request/"root0.done");file<<"unrelated modified metadata";}
    Check(!CompleteCleanupRequest(request,root,cache_root).complete && Read(request/"root0.done")=="unrelated modified metadata");fs::remove_all(base);
  }
  {const auto request=NewRequest(),base=request.parent_path(),root=base/"application",cache_root=base/"cache";
    auto paused=CompleteCleanupRequest(request,root,cache_root,[](CleanupPoint point){if(point==CleanupPoint::JournalPrepared)throw StorageFailure();});Check(!paused.complete && !paused.started);
    const auto original=Read(request/"request");int ready[2];Check(!pipe(ready));const auto pid=fork();Check(pid>=0);
    if(!pid){close(ready[0]);PrepareCleanupRetry(request,root,cache_root);Check(write(ready[1],"1",1)==1);close(ready[1]);usleep(100000);_exit(0);}
    close(ready[1]);char value;Check(read(ready[0],&value,1)==1);close(ready[0]);Check(Read(request/"request")==original && Read(request/"wait.state")==std::to_string(pid)+'\n');
    Check(CompleteCleanupRequest(request,root,cache_root).complete);int status;Check(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==0);fs::remove_all(base);
  }
  {const auto request=NewRequest(),base=request.parent_path(),root=base/"application",cache_root=base/"cache";
    auto paused=CompleteCleanupRequest(request,root,cache_root,[](CleanupPoint point){if(point==CleanupPoint::TransactionCommitted)throw StorageFailure();});Check(!paused.complete && paused.started);
    fs::remove(request/"request");fs::remove(request/"transaction");
    Check(CompleteCleanupRequest(request,root,cache_root).complete && !fs::exists(request));fs::remove_all(base);
  }
  {const auto request=NewRequest(),base=request.parent_path(),root=base/"application",cache_root=base/"cache";
    PrivateDirectory(request).CreateFile("wait.state","unrelated changed content");bool rejected=false;try{PrepareCleanupRetry(request,root,cache_root);}catch(const StorageFailure&){rejected=true;}
    Check(rejected && Read(request/"wait.state")=="unrelated changed content" && fs::exists(root) && fs::exists(cache_root));fs::remove_all(base);
  }
  {const auto request=NewRequest(),base=request.parent_path(),root=base/"application",cache_root=base/"cache";
    auto paused=CompleteCleanupRequest(request,root,cache_root,[](CleanupPoint point){if(point==CleanupPoint::Detached)throw StorageFailure();});Check(paused.started && !paused.complete && !fs::exists(root) && fs::exists(cache_root));
    for(const auto& entry:fs::directory_iterator(base))if(entry.is_directory() && fs::exists(entry.path()/"data/Profiles")){fs::rename(entry.path()/"data",root);break;}
    Check(fs::exists(root/"Profiles"));auto result=CompleteCleanupRequest(request,root,cache_root);Check(!result.complete && fs::exists(root/"Profiles") && fs::exists(cache_root/"owner") && fs::exists(request));fs::remove_all(base);
  }
  {Fixture f;{std::ofstream file(f.Browser()->path()/"Account Web Data");file<<"synthetic spaced database name";}const auto before=FixtureFingerprint(f.root->path());Check(FixtureFingerprint(f.root->path())==before);
    {std::ofstream file(f.Browser()->path()/"fake-session");file<<"changed synthetic payload";}
    Check(FixtureFingerprint(f.root->path())!=before);fs::create_symlink(f.base/"unrelated",f.Browser()->path()/"link");bool rejected=false;try{FixtureFingerprint(f.root->path());}catch(const StorageFailure&){rejected=true;}Check(rejected && Read(f.base/"unrelated")=="preserve");
  }
  for(int stage=0;stage<4;++stage){const auto request=NewRequest(),base=request.parent_path(),root=base/"application",cache_root=base/"cache";
    if(stage)CompleteCleanupRequest(request,root,cache_root,[](CleanupPoint point){if(point==CleanupPoint::JournalPrepared)throw StorageFailure();});
    if(stage>=2)fs::remove(request/"transaction");
    if(stage==3){for(const auto& entry:fs::directory_iterator(base))if(entry.is_directory() && entry.path().filename().string().rfind("StarryFish-cleanup-",0)==0 && !IsCleanupRequest(entry.path())){fs::remove_all(entry.path());break;}}
    PrivateDirectory(root).CreateFile("new-note","synthetic current data stays");const auto a=FixtureFingerprint(root),b=FixtureFingerprint(cache_root);
    auto result=CancelUnstartedCleanup(request,root,cache_root);Check(result.complete && result.request_verified && !fs::exists(request) && FixtureFingerprint(root)==a && FixtureFingerprint(cache_root)==b && FindCleanupRemnants(PrivateDirectory(base)).empty());fs::remove_all(base);
  }
  struct CancelFault {CleanupPoint point;int occurrence;};
  for(const auto fault:{CancelFault{CleanupPoint::CancelCommitted,1},CancelFault{CleanupPoint::CancelJournalRemoved,1},CancelFault{CleanupPoint::CancelJournalRemoved,2},CancelFault{CleanupPoint::CancelRecordRemoved,1},CancelFault{CleanupPoint::CancelRecordRemoved,2}}){
    const auto request=NewRequest(),base=request.parent_path(),root=base/"application",cache_root=base/"cache";CompleteCleanupRequest(request,root,cache_root,[](CleanupPoint point){if(point==CleanupPoint::JournalPrepared)throw StorageFailure();});const auto a=FixtureFingerprint(root),b=FixtureFingerprint(cache_root);
    const auto pid=fork();Check(pid>=0);if(!pid){int hits=0;CancelUnstartedCleanup(request,root,cache_root,[&](CleanupPoint point){if(point==fault.point && ++hits==fault.occurrence)_exit(79);});_exit(80);}
    int status;Check(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==79);Check(!CompleteCleanupRequest(request,root,cache_root).complete);
    Check(CancelUnstartedCleanup(request,root,cache_root).complete && FixtureFingerprint(root)==a && FixtureFingerprint(cache_root)==b && !fs::exists(request));fs::remove_all(base);
  }
  for(int kind=0;kind<8;++kind){const auto request=NewRequest(),base=request.parent_path(),root=base/"application",cache_root=base/"cache";CompleteCleanupRequest(request,root,cache_root,[](CleanupPoint point){if(point==CleanupPoint::JournalPrepared)throw StorageFailure();});
    fs::path journal;for(const auto& entry:fs::directory_iterator(base))if(entry.is_directory() && entry.path().filename().string().rfind("StarryFish-cleanup-",0)==0 && !IsCleanupRequest(entry.path())){journal=entry.path();break;}Check(!journal.empty());
    if(kind==0)PrivateDirectory(journal).CreateFile("foreign","retain");
    if(kind==1){PrivateDirectory(journal).CreateChild("data");PrivateDirectory(journal/"data").CreateFile("foreign","retain");}
    if(kind==2){std::ofstream file(journal/"inventory",std::ios::app);file<<"corrupt";}
    if(kind==3){std::ofstream file(request/"transaction",std::ios::app);file<<"corrupt";}
    if(kind==4){fs::rename(root,base/"original");auto replacement=PrivateDirectory::CreateUnder(base,"application");replacement->CreateFile("foreign","retain");}
    if(kind==5){fs::rename(journal,journal.string()+"-held");PrivateDirectory::CreateUnder(base,journal.filename().string())->CreateFile("foreign","retain");}
    if(kind==6)PrivateDirectory(request).CreateFile("root0.detached","unexpected state");
    if(kind==7)fs::create_symlink(base/"unrelated",journal/"foreign-link");
    const auto a=FixtureFingerprint(root),b=FixtureFingerprint(cache_root);auto result=CancelUnstartedCleanup(request,root,cache_root);Check(!result.complete && !result.started && fs::exists(request) && FixtureFingerprint(root)==a && FixtureFingerprint(cache_root)==b);fs::remove_all(base);
  }
  std::cout<<"PASS explicit closed-data cleanup: owned roots, neighbors, unknown/corrupt files, links, modes, FIFO, mutation, replacement, component binding, both busy locks, durable inventories, process interruption and validated remnant recovery\n";
}
