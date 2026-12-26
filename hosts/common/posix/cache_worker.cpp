#include "cache_worker.h"
#include <chrono>
namespace starryfish::posix::cache {
namespace {
constexpr size_t kQueueBytes=32*1024*1024;
size_t Bytes(const Entry& entry) {return entry.body.size()+entry.headers.size()+entry.url.size();}
size_t Bytes(const std::optional<Entry>& entry) {return entry?Bytes(*entry):0;}
}
Worker::Worker(std::shared_ptr<PrivateDirectory> root,std::function<void()> notify,uint64_t limit)
    :notify_(std::move(notify)),thread_([this,root=std::move(root),limit] {
      Run(root,limit);
      {std::lock_guard<std::mutex> lock(mutex_);finished_=true;}
      Notify();
    }) {}
Worker::~Worker() {Shutdown();thread_.join();}
void Worker::Notify() noexcept {try {if(notify_) notify_();} catch(...) {}}
bool Worker::Shutdown() {std::lock_guard<std::mutex> lock(mutex_);stopping_=true;wake_.notify_one();return finished_;}
bool Worker::Submit(Job job) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto bytes=Bytes(job.entry)+job.url.size();
  if(stopping_ || jobs_.size()>=64 || (job.id && outstanding_>=32) || bytes>kQueueBytes-queued_bytes_) return false;
  queued_bytes_+=bytes;
  if(job.id) ++outstanding_;
  // FIFO keeps clear ordered after already accepted writes and hit acknowledgments.
  jobs_.push_back(std::move(job));wake_.notify_one();return true;
}
bool Worker::Lookup(uint64_t id,std::string url) {
  if(!id || !gbrowser::cache::StaticUrl(url)) return false;
  return Submit({Kind::Lookup,id,std::move(url),{}});
}
bool Worker::Store(uint64_t id,Entry entry) {
  if(!id || !entry.expected_length || entry.expected_length>gbrowser::cache::kBodyLimit || entry.body.size()!=entry.expected_length ||
      entry.headers.size()>16384 || !gbrowser::cache::StaticUrl(entry.url)) return false;
  return Submit({Kind::Store,id,{},std::move(entry)});
}
bool Worker::Hit(const Entry& entry) {
  if(!entry.generation || !gbrowser::cache::StaticUrl(entry.url)) return false;
  return Submit({Kind::Hit,0,entry.url,{},entry.generation,Now()});
}
bool Worker::Clear(uint64_t id) {return id && Submit({Kind::Clear,id,{},{}});}
std::deque<Result> Worker::Take() {
  std::lock_guard<std::mutex> lock(mutex_);std::deque<Result> ready;
  while(!results_.empty() && ready.size()<2) {
    result_bytes_-=Bytes(results_.front().entry);--outstanding_;ready.push_back(std::move(results_.front()));results_.pop_front();
  }
  return ready;
}
WorkerStats Worker::stats() {std::lock_guard<std::mutex> lock(mutex_);return stats_;}
void Worker::Run(const std::shared_ptr<PrivateDirectory>& root,uint64_t limit) {
  std::unique_ptr<DiskCache> disk;uint64_t errors=0;
  try {disk=std::make_unique<DiskCache>(root,limit);} catch(...) {++errors;}
  const auto status=[&] {
    WorkerStats value;static_cast<Stats&>(value)=disk?disk->stats():Stats{};value.errors+=errors;value.initialized=true;return value;
  };
  {std::lock_guard<std::mutex> lock(mutex_);stats_=status();}Notify();
  auto maintenance=std::chrono::steady_clock::now()+std::chrono::minutes(1);
  for(;;) {
    Job job;
    {
      std::unique_lock<std::mutex> lock(mutex_);wake_.wait_until(lock,maintenance,[&]{return stopping_ || !jobs_.empty();});
      if(stopping_ && jobs_.empty()) return;
      if(std::chrono::steady_clock::now()>=maintenance) {
        lock.unlock();try {if(disk) disk->PurgeIdle(Now());} catch(...) {++errors;}lock.lock();stats_=status();
        maintenance=std::chrono::steady_clock::now()+std::chrono::minutes(1);
      }
      if(jobs_.empty()) continue;
      job=std::move(jobs_.front());jobs_.pop_front();queued_bytes_-=Bytes(job.entry)+job.url.size();
    }
    Result result;result.id=job.id;
    try {
      if(disk) {
        if(job.kind==Kind::Lookup) result.entry=disk->Lookup(job.url,Now());
        else if(job.kind==Kind::Store) {const auto before=disk->stats().writes;disk->Store(job.entry,Now());result.stored=disk->stats().writes>before;}
        else if(job.kind==Kind::Hit) disk->Hit(job.url,job.generation,job.hit_time);
        else {disk->Clear();result.cleared=true;}
      }
    } catch(...) {++errors;}
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if(Bytes(result.entry)>kQueueBytes-result_bytes_) {result.entry.reset();++errors;}
      stats_=status();result.stats=stats_;
      if(job.id) {result_bytes_+=Bytes(result.entry);results_.push_back(std::move(result));}
    }
    if(job.id) Notify();
  }
}
}
