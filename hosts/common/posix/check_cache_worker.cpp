#include "cache_worker.h"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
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
using Clock=std::chrono::steady_clock;
void Check(bool value,const char* message) {if(!value) throw std::runtime_error(message);}
struct Temporary {
  fs::path path;
  Temporary() {char name[]=SF_FIXTURE_PATH "/starryfish-cache-worker-XXXXXX";const auto value=mkdtemp(name);Check(value,"worker temporary directory");path=value;}
  ~Temporary() {fs::remove_all(path);} // Only this fixture's newly generated root.
  auto Directory(const std::string& name) {return PrivateDirectory::CreateUnder(path,name);}
};
struct Wake {
  std::mutex mutex;std::condition_variable cv;uint64_t count=0,seen=0;
  void Notify() {std::lock_guard<std::mutex> lock(mutex);++count;cv.notify_all();}
  void Wait() {
    std::unique_lock<std::mutex> lock(mutex);
    Check(cv.wait_for(lock,std::chrono::seconds(5),[&]{return seen!=count;}),"worker completion timeout");seen=count;
  }
  uint64_t Count() {std::lock_guard<std::mutex> lock(mutex);return count;}
  void Until(uint64_t expected) {
    std::unique_lock<std::mutex> lock(mutex);
    Check(cv.wait_for(lock,std::chrono::seconds(5),[&]{return count>=expected;}),"worker queued results timeout");
  }
};
struct Replies {
  cache::Worker& worker;Wake& wake;std::map<uint64_t,cache::Result> pending;
  cache::Result Get(uint64_t id) {
    const auto deadline=Clock::now()+std::chrono::seconds(10);
    while(!pending.count(id)) {
      for(auto& result:worker.Take()) Check(pending.emplace(result.id,std::move(result)).second,"duplicate completion");
      if(pending.count(id)) break;
      Check(Clock::now()<deadline,"worker result deadline");wake.Wait();
    }
    auto result=std::move(pending.at(id));pending.erase(id);return result;
  }
  void Stop() {while(!worker.Shutdown()) wake.Wait();}
};
struct Hold {
  std::mutex mutex;std::condition_variable cv;bool entered=false,released=false;
  void Enter() {std::unique_lock<std::mutex> lock(mutex);if(entered) return;entered=true;cv.notify_all();cv.wait(lock,[&]{return released;});}
  void Wait() {std::unique_lock<std::mutex> lock(mutex);Check(cv.wait_for(lock,std::chrono::seconds(5),[&]{return entered;}),"initialization hold timeout");}
  void Release() {std::lock_guard<std::mutex> lock(mutex);released=true;cv.notify_all();}
  ~Hold() {Release();}
};
struct Release {Hold& hold;~Release() {hold.Release();}};
int main() {
  umask(0077);Temporary temp;
  cache::Entry entry;entry.url="https://game.granbluefantasy.jp/assets/fixture.png?v=123";entry.stored=cache::Now();entry.expires=entry.stored+600;
  entry.body="DATA";entry.expected_length=4;entry.headers="Content-Type: image/png\r\n";
  auto root=temp.Directory("normal");
  {
    Wake wake;cache::Worker worker(root,[&]{wake.Notify();});Replies replies{worker,wake,{}};
    Check(worker.Store(1,entry),"store not queued");const auto stored=replies.Get(1);
    Check(stored.stored && stored.stats.initialized && stored.stats.available && stored.stats.writes==1,"store not published");
    auto invalid=entry;invalid.body.pop_back();Check(!worker.Store(2,invalid),"partial response queued");
    Check(!worker.Lookup(0,entry.url) && !worker.Lookup(2,"https://game.granbluefantasy.jp/rest/raid/start.json"),"invalid lookup queued");
    Check(worker.Lookup(2,entry.url),"lookup not queued");auto hit=replies.Get(2);Check(hit.entry && hit.entry->body=="DATA","worker payload changed");
    Check(worker.Hit(*hit.entry) && worker.Clear(3) && worker.Lookup(4,entry.url),"ordered work not queued");
    Check(replies.Get(3).cleared && !replies.Get(4).entry,"clear reordered behind lookup");
    Check(worker.Hit(*hit.entry) && worker.Store(5,entry) && worker.Clear(6) && worker.Lookup(7,entry.url),"barrier jobs not queued");
    Check(replies.Get(5).stored && replies.Get(6).cleared && !replies.Get(7).entry,"write revived cleared cache");
    replies.Stop();Check(!worker.Lookup(8,entry.url) && !worker.Clear(9) && !worker.Store(10,entry),"stopped worker accepted job");
    cache::DiskCache reopened(root);Check(reopened.stats().files==0,"shutdown kept lock or data");
  }
  {
    Wake wake;Hold hold;cache::Worker worker(temp.Directory("count"),[&]{hold.Enter();wake.Notify();});Replies replies{worker,wake,{}};Release release{hold};hold.Wait();
    bool accepted=true;for(uint64_t id=1;id<=32;++id) accepted=worker.Lookup(id,entry.url)&&accepted;
    const bool rejected=!worker.Lookup(33,entry.url);hold.Release();Check(accepted && rejected,"outstanding request budget");
    for(uint64_t id=1;id<=32;++id) Check(!replies.Get(id).entry,"empty bounded cache hit");
    replies.Stop();
  }
  auto large=entry;large.expected_length=gbrowser::cache::kBodyLimit-4096;large.body.assign(large.expected_length,'x');
  {
    Wake wake;Hold hold;cache::Worker worker(temp.Directory("bytes"),[&]{hold.Enter();wake.Notify();},0);Replies replies{worker,wake,{}};Release release{hold};hold.Wait();
    bool accepted=true;for(uint64_t id=1;id<=4;++id) accepted=worker.Store(id,large)&&accepted;
    const bool rejected=!worker.Store(5,large);hold.Release();Check(accepted && rejected,"queued byte budget");
    for(uint64_t id=1;id<=4;++id) Check(!replies.Get(id).stored,"zero quota wrote data");
    replies.Stop();
  }
  {
    Wake wake;cache::Worker worker(temp.Directory("results"),[&]{wake.Notify();});Replies replies{worker,wake,{}};
    Check(worker.Store(1,large) && replies.Get(1).stored,"large fixture store");wake.Until(2);const auto notifications=wake.Count();
    for(uint64_t id=2;id<=6;++id) Check(worker.Lookup(id,large.url),"bounded result lookup");
    wake.Until(notifications+5);size_t hits=0;uint64_t errors=0;
    for(uint64_t id=2;id<=6;++id) {auto result=replies.Get(id);hits+=bool(result.entry);errors=result.stats.errors;}
    Check(hits==4 && errors>=1,"result byte budget not enforced");replies.Stop();
  }
  {
    auto unknown=temp.Directory("unavailable");unknown->CreateFile("note","retain");Wake wake;
    cache::Worker worker(unknown,[&]{wake.Notify();});Replies replies{worker,wake,{}};
    Check(worker.Lookup(1,entry.url) && worker.Clear(2),"unavailable worker did not complete requests");auto miss=replies.Get(1);
    Check(!miss.entry && miss.stats.initialized && !miss.stats.available && miss.stats.errors>0 && !replies.Get(2).cleared,"initialization failure not explicit");
    replies.Stop();Check(unknown->Read("note")=="retain","failed worker modified unrelated data");
  }
  std::cout<<"PASS asynchronous cache worker: exact bodies, ordered clear, queue/result bounds, initialization failure, completion identity and draining shutdown; browser NOT_STARTED\n";
}
