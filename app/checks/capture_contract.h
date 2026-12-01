#pragma once
#include "../src/capture_session.h"
#include "../src/capture_redaction.h"
#include <limits>
#include <stdexcept>
namespace gbrowser::checks {
inline void CaptureContract() {
  using namespace gbrowser::capture;
  const auto check=[](bool ok){if(!ok) throw std::runtime_error("capture session contract mismatch");};
  const auto rejects=[&](auto operation,const char* error){
    bool rejected=false;
    try {operation();} catch(const std::runtime_error& e) {rejected=std::string(e.what())==error;}
    check(rejected);
  };
  uint64_t wall=100000,mono=500;
  SessionModel session("fixture",8192,2048,{[&]{return wall;},[&]{return mono;}});
  check(session.Current().state=="idle");
  for(double value:{0.,601.,1.5,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()})
    rejects([&]{session.Start(value);},"duration_must_be_integer_1_to_600");
  const auto start=session.Start();const auto id=start.capture_id;
  check(start.deadline_ms-start.started_at_ms==120000 && start.state=="active");
  rejects([&]{session.Start();},"capture_already_active");
  rejects([&]{session.Read("other");},"unknown_capture_id");
  for(int i=1;i<=2;++i) session.Add(id,[&](uint64_t record,uint64_t time,size_t limit){
    check(record==static_cast<uint64_t>(i) && time==wall && limit==2048);
    return EncodedRecord{std::to_string(record),false};
  });
  auto first=session.Read(id,0,1),second=session.Read(id,first.next_cursor,1);
  check(first.records==std::vector<std::string>{"1"} && first.has_more && !first.cursor_gap);
  check(second.records==std::vector<std::string>{"2"} && !second.has_more && second.next_cursor==2);
  for(double value:{-1.,.5,3.,std::numeric_limits<double>::quiet_NaN()})
    rejects([&]{session.Read(id,value);},"invalid_pagination");
  for(double value:{0.,1.5,101.,std::numeric_limits<double>::infinity()})
    rejects([&]{session.Read(id,0,value);},"invalid_pagination");
  wall+=1000000;mono+=119999;check(session.Active()==id);
  wall=1;++mono;check(session.Get(id).state=="expired" && session.Active().empty());
  bool formatted=false;
  session.Add(id,[&](auto,auto,auto){formatted=true;return EncodedRecord{};});check(!formatted);
  session.Clear();auto cleared=session.Current();
  check(cleared.state=="cleared" && cleared.capture_id.empty() && cleared.record_count==0 && cleared.buffer_bytes==0 &&
      cleared.next_cursor==0 && cleared.started_at_ms==0 && cleared.deadline_ms==0);
  rejects([&]{session.Get(id);},"unknown_capture_id");
  const auto current=session.Start(600).capture_id;check(current!=id);
  for(int i=0;i<20;++i) session.Add(current,[](auto,auto,auto){return EncodedRecord{std::string(1000,'x'),false};});
  auto page=session.Read(current);check(page.cursor_gap && !page.has_more && page.next_cursor==20 && page.status.dropped_records>0);
  check(page.status.buffer_bytes<=8192 && page.status.record_count==page.records.size());
  session.Add(current,[](auto,auto,auto){return EncodedRecord{std::string(3000,'x'),true};});
  page=session.Read(current,20);check(page.records.empty() && page.cursor_gap && page.next_cursor==21 && !page.has_more);
  session.Filtered(current);session.Loss(current);
  check(session.Get(current).truncated_records==1 && session.Get(current).filtered_requests==1);
  session.Stop();session.Add(current,[&](auto,auto,auto){formatted=true;return EncodedRecord{};});check(!formatted);
  cleared=session.Clear(current);
  check(cleared.dropped_records==0 && cleared.truncated_records==0 && cleared.filtered_requests==0);
  const auto next=session.Start(1).capture_id;session.Add(next,[](auto,auto,auto){return EncodedRecord{std::string(10000,'x'),true};});
  page=session.Read(next);check(page.records.empty() && page.cursor_gap && !page.has_more && page.next_cursor==1);
  // The page byte budget is independent of the per-session and per-record limits.
  SessionModel large("large",12*1024*1024,2*1024*1024);
  const auto big=large.Start().capture_id;
  for(int i=0;i<3;++i) large.Add(big,[](auto,auto,auto){return EncodedRecord{std::string(1500000,'x'),false};});
  page=large.Read(big);check(page.records.size()==2 && page.has_more && page.next_cursor==2);
  page=large.Read(big,page.next_cursor);check(page.records.size()==1 && !page.has_more);
  mono=0;
  SessionModel rolling("rolling",4096,1024,{[&]{return wall;},[&]{return mono;}});
  const auto continuous=rolling.Start(std::nullopt);
  const auto rolling_id=continuous.capture_id;
  check(continuous.mode=="rolling" && continuous.retention_seconds==600 && continuous.deadline_ms==0);
  const auto format=[](auto seq,auto,auto){return EncodedRecord{std::to_string(seq),false};};
  rolling.Add(rolling_id,format);
  mono=300000;rolling.Add(rolling_id,format);
  wall+=86400000;mono=599999;
  check(rolling.Get(rolling_id).record_count==2);
  mono=600000;rolling.Tick();
  --mono; // A subsequent read cannot be the operation that expired the first record.
  page=rolling.Read(rolling_id);
  check(page.records==std::vector<std::string>{"2"} && page.cursor_gap && !page.has_more &&
        page.status.expired_records==1 && page.status.dropped_records==0 && page.next_cursor==2);
  mono=900000;page=rolling.Read(rolling_id);
  check(page.records.empty() && page.cursor_gap && !page.has_more && page.next_cursor==2 &&
        page.status.buffer_bytes==0 && page.status.expired_records==2 && rolling.Active()==rolling_id);
  rolling.Add(rolling_id,format);
  rolling.Add(rolling_id,[](auto,auto,auto){return EncodedRecord{std::string(5000,'x'),true};});
  page=rolling.Read(rolling_id,2);
  check(page.records==std::vector<std::string>{"3"} && page.cursor_gap && page.next_cursor==4 &&
        page.status.record_count==1 && page.status.dropped_records==1 && page.status.expired_records==2);
  mono+=300000;rolling.Add(rolling_id,format);
  mono+=300000;rolling.Stop();
  mono+=86400000;page=rolling.Read(rolling_id,4);
  check(page.status.state=="stopped" && page.status.expired_records==3 && page.records==std::vector<std::string>{"5"});
  const auto replacement=rolling.Start();
  check(replacement.capture_id!=rolling_id && replacement.mode=="bounded" && !replacement.retention_seconds &&
        !replacement.expired_records && !replacement.record_count);
  for(const auto& input:{"https://name:hidden@example.test/?turn=3&%2573ession=hidden#password=hidden",
      "data:text/plain,hidden","https://example.test/?api_key=hidden;token=hidden"}) {
    bool redacted=false;const auto result=RedactUrl(input,redacted);
    check(redacted && result.find("hidden")==std::string::npos);
  }
  bool redacted=false;check(RedactPairs("turn=3&password=hidden",redacted)=="turn=3&password=[REDACTED]" && redacted);
}
}
