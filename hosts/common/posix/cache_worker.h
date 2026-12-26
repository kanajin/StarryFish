#pragma once
#include "cache_disk.h"
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
namespace starryfish::posix::cache {
struct WorkerStats : Stats {bool initialized=false;};
struct Result {uint64_t id=0;std::optional<Entry> entry;WorkerStats stats;bool cleared=false,stored=false;};
// notify runs on the disk thread; the host posts a task to drain Take().
class Worker {
 public:
  Worker(std::shared_ptr<PrivateDirectory> root,std::function<void()> notify,uint64_t limit=gbrowser::cache::kDiskLimit);
  ~Worker();
  bool Lookup(uint64_t id,std::string url);
  bool Store(uint64_t id,Entry entry);
  bool Hit(const Entry& entry);
  bool Clear(uint64_t id);
  std::deque<Result> Take();
  WorkerStats stats();
  bool Shutdown();
 private:
  enum class Kind {Lookup,Store,Hit,Clear};
  struct Job {Kind kind;uint64_t id;std::string url;Entry entry;uint64_t generation=0,hit_time=0;};
  bool Submit(Job);
  void Run(const std::shared_ptr<PrivateDirectory>& root,uint64_t limit);
  void Notify() noexcept;
  std::function<void()> notify_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::deque<Job> jobs_;
  std::deque<Result> results_;
  WorkerStats stats_;
  size_t queued_bytes_=0,result_bytes_=0,outstanding_=0;
  bool stopping_=false,finished_=false;
  std::thread thread_;
};
}
