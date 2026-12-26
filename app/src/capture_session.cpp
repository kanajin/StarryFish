#include "capture_session.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <stdexcept>
namespace gbrowser::capture {
Clock SystemClock() {
  return {[]{return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());},
      []{return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}};
}
SessionModel::SessionModel(std::string process,size_t capacity,size_t record_limit,Clock clock):clock_(std::move(clock)),process_(std::move(process)) {
  if(capacity<4096 || record_limit<1024 || record_limit>capacity || !clock_.wall || !clock_.monotonic || process_.empty()) throw std::invalid_argument("capture limits");
  state_.capacity_bytes=capacity;state_.record_limit_bytes=record_limit;
}
void SessionModel::EvictFront() {
  evicted_through_=std::max(evicted_through_,records_.front().id);
  state_.buffer_bytes-=records_.front().json.size()+128;
  records_.pop_front();
}
void SessionModel::Expire() {
  if(state_.state!="active") return;
  const auto tick=clock_.monotonic();
  if(!state_.retention_seconds) {
    if(tick>=monotonic_deadline_) state_.state="expired";
    return;
  }
  while(!records_.empty() && tick>=records_.front().observed_tick &&
        tick-records_.front().observed_tick>=state_.retention_seconds*1000) {
    EvictFront();
    ++state_.expired_records;
  }
}
void SessionModel::Check(const std::string& id) const {if(state_.capture_id.empty() || id!=state_.capture_id) throw std::runtime_error("unknown_capture_id");}
Status SessionModel::Snapshot() const {auto result=state_;result.record_count=records_.size();result.next_cursor=next_-1;return result;}
void SessionModel::ClearLocked() {
  records_.clear();state_.buffer_bytes=0;state_.capture_id.clear();state_.state="cleared";
  state_.mode="bounded";state_.retention_seconds=state_.expired_records=evicted_through_=0;
  state_.started_at_ms=state_.deadline_ms=monotonic_deadline_=0;next_=1;
  state_.dropped_records=state_.truncated_records=state_.filtered_requests=0;
}
Status SessionModel::Start(std::optional<double> duration_seconds) {
  if(duration_seconds && (!std::isfinite(*duration_seconds) || *duration_seconds<1 || *duration_seconds>600 ||
                          std::floor(*duration_seconds)!=*duration_seconds))
    throw std::runtime_error("duration_must_be_integer_1_to_600");
  std::lock_guard<std::mutex> lock(mutex_);Expire();
  if(state_.state=="active") throw std::runtime_error("capture_already_active");
  ClearLocked();state_.started_at_ms=clock_.wall();
  if(duration_seconds) {
    const auto duration=static_cast<uint64_t>(*duration_seconds)*1000;
    state_.deadline_ms=state_.started_at_ms+duration;
    monotonic_deadline_=clock_.monotonic()+duration;
  } else {
    state_.mode="rolling";
    state_.retention_seconds=600;
  }
  state_.capture_id=process_+"-"+std::to_string(state_.started_at_ms)+"-"+std::to_string(++serial_);state_.state="active";return Snapshot();
}
Status SessionModel::Get(const std::string& id) {std::lock_guard<std::mutex> lock(mutex_);Expire();Check(id);return Snapshot();}
Status SessionModel::Current() {std::lock_guard<std::mutex> lock(mutex_);Expire();return Snapshot();}
Status SessionModel::Stop(const std::string& id) {std::lock_guard<std::mutex> lock(mutex_);Expire();Check(id);state_.state="stopped";return Snapshot();}
Status SessionModel::Clear(const std::string& id) {std::lock_guard<std::mutex> lock(mutex_);Expire();Check(id);ClearLocked();return Snapshot();}
void SessionModel::Stop() {std::lock_guard<std::mutex> lock(mutex_);Expire();if(state_.state=="active") state_.state="stopped";}
void SessionModel::Clear() {std::lock_guard<std::mutex> lock(mutex_);ClearLocked();}
void SessionModel::Tick() {std::lock_guard<std::mutex> lock(mutex_);Expire();}
std::string SessionModel::Active() {std::lock_guard<std::mutex> lock(mutex_);Expire();return state_.state=="active"?state_.capture_id:"";}
Page SessionModel::Read(const std::string& id,double cursor,double limit) {
  std::lock_guard<std::mutex> lock(mutex_);Expire();Check(id);
  if(!std::isfinite(cursor) || !std::isfinite(limit) || cursor<0 || cursor>static_cast<double>(next_-1) || std::floor(cursor)!=cursor ||
      limit<1 || limit>100 || std::floor(limit)!=limit) throw std::runtime_error("invalid_pagination");
  Page page;page.status=Snapshot();page.next_cursor=static_cast<uint64_t>(cursor);
  page.cursor_gap=page.next_cursor<evicted_through_;
  size_t bytes=0;
  for(const auto& record:records_) {
    if(record.id<=page.next_cursor) continue;
    if(page.records.size()>=static_cast<size_t>(limit) || (!page.records.empty() && bytes+record.json.size()>4*1024*1024)) break;
    page.records.push_back(record.json);bytes+=record.json.size();page.next_cursor=record.id;
  }
  // Dropped tail records must not leave a reader polling an unreachable cursor.
  if(page.next_cursor+1<next_ && (records_.empty() || page.next_cursor>=records_.back().id)) {
    page.cursor_gap=true;page.next_cursor=next_-1;
  }
  page.has_more=page.next_cursor+1<next_;return page;
}
void SessionModel::Add(const std::string& id,const Formatter& formatter) {
  std::lock_guard<std::mutex> lock(mutex_);Expire();
  if(id!=state_.capture_id || state_.state!="active") return;
  auto record=formatter(next_,clock_.wall(),state_.record_limit_bytes);const auto record_id=next_++;
  if(record.truncated) ++state_.truncated_records;
  // Reject an oversized metadata record before it can displace readable records.
  if(record.json.size()>state_.record_limit_bytes-128) {
    evicted_through_=record_id;++state_.dropped_records;return;
  }
  const auto cost=record.json.size()+128;
  while(!records_.empty() && cost>state_.capacity_bytes-state_.buffer_bytes) {
    EvictFront();++state_.dropped_records;
  }
  records_.push_back({record_id,clock_.monotonic(),std::move(record.json)});
  state_.buffer_bytes+=cost;
}
void SessionModel::Loss(const std::string& id) {std::lock_guard<std::mutex> lock(mutex_);Expire();if(state_.capture_id==id && state_.state=="active") ++state_.dropped_records;}
void SessionModel::Filtered(const std::string& id) {std::lock_guard<std::mutex> lock(mutex_);Expire();if(state_.capture_id==id && state_.state=="active") ++state_.filtered_requests;}
}
