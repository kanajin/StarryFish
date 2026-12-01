#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
namespace gbrowser::capture {
struct Clock { std::function<uint64_t()> wall,monotonic; };
Clock SystemClock();
struct Status {
  std::string capture_id,state="idle",mode="bounded";
  uint64_t retention_seconds=0,expired_records=0;
  uint64_t started_at_ms=0,deadline_ms=0,next_cursor=0,dropped_records=0,truncated_records=0,filtered_requests=0;
  size_t buffer_bytes=0,record_count=0,capacity_bytes=0,record_limit_bytes=0;
};
struct Page { Status status; std::vector<std::string> records; uint64_t next_cursor=0; bool cursor_gap=false,has_more=false; };
struct EncodedRecord { std::string json; bool truncated=false; };
// The host formats already-sanitized JSON while the session lock is held.
// No platform objects, raw response buffers or persistent storage live here.
class SessionModel {
 public:
  using Formatter=std::function<EncodedRecord(uint64_t record_id,uint64_t observed_at_ms,size_t record_limit)>;
  explicit SessionModel(std::string process,size_t capacity=128*1024*1024,size_t record_limit=2*1024*1024,Clock clock=SystemClock());
  // A duration selects bounded capture. Rolling capture has no deadline.
  Status Start(std::optional<double> duration_seconds=120);
  Status Get(const std::string& id);
  Status Current();
  Status Stop(const std::string& id);
  Status Clear(const std::string& id);
  void Stop();
  void Clear();
  void Tick();
  std::string Active();
  Page Read(const std::string& id,double cursor=0,double limit=100);
  void Add(const std::string& id,const Formatter&);
  void Loss(const std::string& id);
  void Filtered(const std::string& id);
 private:
  struct Record { uint64_t id,observed_tick; std::string json; };
  void EvictFront();
  void Expire();
  void Check(const std::string& id) const;
  void ClearLocked();
  Status Snapshot() const;
  std::mutex mutex_;
  Clock clock_;
  std::string process_;
  Status state_;
  std::deque<Record> records_;
  uint64_t serial_=0,next_=1,monotonic_deadline_=0,evicted_through_=0;
};
}
