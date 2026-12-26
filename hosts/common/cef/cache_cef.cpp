#include "cache_cef.h"
#include "cache_policy.h"
#include "gbf_policy.h"
#include "include/base/cef_callback.h"
#include "include/cef_browser.h"
#include "include/cef_request.h"
#include "include/cef_response.h"
#include "include/cef_response_filter.h"
#include "include/cef_resource_handler.h"
#include "include/wrapper/cef_closure_task.h"
#include <algorithm>
#include <cstring>
namespace starryfish::posix::cache {
namespace {
CefRefPtr<CefTask> Closure(std::function<void()> work) {
  return CefCreateClosureTask(base::BindOnce([](std::function<void()> task){task();},std::move(work)));
}
}
std::shared_ptr<Service> Service::Create(std::shared_ptr<PrivateDirectory> root) {
  auto self=std::shared_ptr<Service>(new Service);
  const std::weak_ptr<Service> weak=self;
  self->worker_=std::make_unique<Worker>(std::move(root),[weak] {
    CefPostTask(TID_IO,Closure([weak] {if(auto service=weak.lock();service && service->ready_) service->Drain();}));
  });
  self->ready_=true;
  CefPostTask(TID_IO,Closure([weak] {if(auto service=weak.lock()) service->Drain();}));
  return self;
}
void Service::Enable(bool enabled) {if(enabled_.exchange(enabled)!=enabled) ++cache_epoch_;}
void Service::Network(bool ready) {if(network_.exchange(ready)!=ready) ++network_epoch_;}
Token Service::Snapshot(const std::shared_ptr<View>& view) const {return {view?view->epoch.load():0,network_epoch_,cache_epoch_};}
bool Service::Authority(const std::shared_ptr<View>& view,Token token) const {
  return !stopping_ && network_ && view && view->allowed && view->epoch==token.view && network_epoch_==token.network;
}
bool Service::Current(const std::shared_ptr<View>& view,Token token) const {
  return Authority(view,token) && enabled_ && !clearing_ && cache_epoch_==token.cache;
}
bool Service::Lookup(std::string url,std::function<void(std::optional<Entry>)> done) {
  if(stopping_ || lookups_.size()>=16 || !worker_->stats().available) return false;
  const auto id=++serial_;
  if(!worker_->Lookup(id,std::move(url))) return false;
  lookups_.emplace(id,std::move(done));
  const std::weak_ptr<Service> weak=shared_from_this();
  CefPostDelayedTask(TID_IO,Closure([weak,id] {if(auto self=weak.lock()) self->Finish(id,{});}),250);
  return true;
}
void Service::Finish(uint64_t id,std::optional<Entry> entry) {
  auto found=lookups_.find(id);if(found==lookups_.end()) return;
  auto done=std::move(found->second);lookups_.erase(found);done(std::move(entry));
}
void Service::Drain() {
  for(auto& result:worker_->Take()) {
    if(result.id==clear_id_) {clear_id_=0;ClearResult(result.cleared);}
    else Finish(result.id,std::move(result.entry));
  }
}
void Service::Store(Entry entry) {if(!stopping_) worker_->Store(++serial_,std::move(entry));}
void Service::Hit(const Entry& entry) {if(!stopping_ && worker_->Hit(entry)) ++hits_;}
bool Service::AcquireBody() {if(stopping_) return false;auto count=bodies_.load();while(count<4) {if(bodies_.compare_exchange_weak(count,count+1)) return true;}return false;}
void Service::ReleaseBody() {--bodies_;}
bool Service::AcquireReplay() {if(stopping_) return false;auto count=replays_.load();while(count<4) {if(replays_.compare_exchange_weak(count,count+1)) return true;}return false;}
void Service::ReleaseReplay() {--replays_;}
void Service::ClearResult(bool success) {
  clearing_=false;auto done=std::move(clear_done_);
  if(done) CefPostTask(TID_UI,Closure([done=std::move(done),success] {done(success);}));
}
void Service::Clear(std::function<void(bool)> done) {
  if(stopping_ || clearing_.exchange(true)) {done(false);return;}
  ++cache_epoch_;
  CefPostTask(TID_IO,Closure([self=shared_from_this(),done=std::move(done)]() mutable {
    self->clear_done_=std::move(done);self->clear_id_=++self->serial_;
    if(!self->worker_->Clear(self->clear_id_)) {self->clear_id_=0;self->ClearResult(false);}
  }));
}
bool Service::Shutdown() {
  if(!stopping_.exchange(true)) {
    Network(false);
    CefPostTask(TID_IO,Closure([self=shared_from_this()] {
      while(!self->lookups_.empty()) self->Finish(self->lookups_.begin()->first,{});
      if(self->clear_done_) {self->clear_id_=0;self->ClearResult(false);}
      self->io_stopped_=true;
    }));
  }
  return worker_->Shutdown() && io_stopped_;
}
namespace {
class Rejected : public CefResourceHandler {
 public:
  bool Open(CefRefPtr<CefRequest>,bool& handle,CefRefPtr<CefCallback>) override {handle=true;return false;}
  void GetResponseHeaders(CefRefPtr<CefResponse> response,int64_t& length,CefString&) override {response->SetError(ERR_ABORTED);length=0;}
  void Cancel() override {}
 private: IMPLEMENT_REFCOUNTING(Rejected);
};
bool Game(const std::string& url) {return gbrowser::cache::GameDocument(url) && !gbrowser::IsGbfLoginUrl(url);}
bool Source(CefRefPtr<CefBrowser> browser,CefRefPtr<CefFrame> frame) {
  if(!browser || !browser->IsValid() || !frame || !frame->IsValid() || !Game(frame->GetURL())) return false;
  const auto main=browser->GetMainFrame();return main && main->IsValid() && Game(main->GetURL());
}
bool ResourceType(cef_resource_type_t type) {
  return type==RT_IMAGE || type==RT_SCRIPT || type==RT_STYLESHEET || type==RT_FONT_RESOURCE || type==RT_MEDIA;
}
gbrowser::cache::Request Request(CefRefPtr<CefRequest> request) {
  // Explicit reloads bypass the optional host cache as well as Chromium's.
  if (request->GetFlags() & (UR_FLAG_SKIP_CACHE | UR_FLAG_DISABLE_CACHE)) return {};
  gbrowser::cache::Request result{request->GetURL(),request->GetMethod(),{}};
  CefRequest::HeaderMap headers;request->GetHeaderMap(headers);
  for(const auto& [name,value]:headers) result.headers.emplace_back(name,value);
  return result;
}
class Replay : public CefResourceHandler {
 public:
  Replay(std::shared_ptr<Service> service,std::shared_ptr<View> view,Token token,std::shared_ptr<Entry> entry)
      :service_(std::move(service)),view_(std::move(view)),token_(token),entry_(std::move(entry)){}
  bool Open(CefRefPtr<CefRequest>,bool& handle,CefRefPtr<CefCallback>) override {handle=true;return Valid();}
  void GetResponseHeaders(CefRefPtr<CefResponse> response,int64_t& length,CefString&) override {
    const auto headers=gbrowser::cache::ReplayHeaders(*entry_,Now());
    if(!Valid() || headers.empty()) {response->SetError(ERR_ABORTED);length=0;return;}
    CefResponse::HeaderMap map;size_t start=0;
    while(start<headers.size()) {
      const auto end=headers.find("\r\n",start),colon=headers.find(':',start);
      if(end==headers.npos || colon==headers.npos || colon>=end) {response->SetError(ERR_FAILED);length=0;return;}
      auto name=headers.substr(start,colon-start),value=headers.substr(colon+1,end-colon-1);
      if(!value.empty() && value.front()==' ') value.erase(0,1);
      map.emplace(name,value);
      std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return c>='A'&&c<='Z'?c+32:c;});
      if(name=="content-type") response->SetMimeType(value.substr(0,value.find(';')));
      start=end+2;
    }
    response->SetStatus(200);response->SetStatusText("OK");response->SetHeaderMap(map);length=entry_->body.size();
  }
  bool Read(void* output,int count,int& read,CefRefPtr<CefResourceReadCallback>) override {
    read=0;if(!Valid()) {read=ERR_ABORTED;return false;}
    if(count<=0 || position_==entry_->body.size()) return false;
    read=static_cast<int>(std::min(static_cast<size_t>(count),entry_->body.size()-position_));
    std::memcpy(output,entry_->body.data()+position_,read);position_+=read;return true;
  }
  void Cancel() override {cancelled_=true;}
 private:
  bool Valid() const {return !cancelled_ && service_->Current(view_,token_) && !gbrowser::cache::ReplayHeaders(*entry_,Now()).empty();}
  std::shared_ptr<Service> service_;std::shared_ptr<View> view_;Token token_;std::shared_ptr<Entry> entry_;
  size_t position_=0;std::atomic<bool> cancelled_{false};
  IMPLEMENT_REFCOUNTING(Replay);
};
struct Body {Entry entry;bool valid=true;};
class BodyFilter : public CefResponseFilter {
 public:
  explicit BodyFilter(std::shared_ptr<Body> body):body_(std::move(body)){}
  bool InitFilter() override {return true;}
  FilterStatus Filter(void* input,size_t input_size,size_t& read,void* output,size_t output_size,size_t& written) override {
    read=written=std::min(input_size,output_size);
    if(read) {
      std::memcpy(output,input,read);
      if(body_->valid) {
        if(read>body_->entry.expected_length-body_->entry.body.size()) {body_->valid=false;body_->entry.body.clear();}
        else body_->entry.body.append(static_cast<const char*>(input),read);
      }
    }
    return read==input_size?RESPONSE_FILTER_DONE:RESPONSE_FILTER_NEED_MORE_DATA;
  }
 private:
  std::shared_ptr<Body> body_;
  IMPLEMENT_REFCOUNTING(BodyFilter);
};
class Handler : public CefResourceRequestHandler {
 public:
  Handler(std::shared_ptr<Service> service,std::shared_ptr<View> view,std::function<bool(const std::string&)> allowed,Fallback fallback)
      :service_(std::move(service)),view_(std::move(view)),allowed_(std::move(allowed)),fallback_(std::move(fallback)){}
  cef_return_value_t OnBeforeResourceLoad(CefRefPtr<CefBrowser> browser,CefRefPtr<CefFrame> frame,CefRefPtr<CefRequest> request,CefRefPtr<CefCallback> callback) override {
    const bool first=!started_;started_=true;
    if(!first && eligible_ && !service_->Authority(view_,token_)) return RV_CANCEL;
    const bool chain_allowed=first || (eligible_ && service_->Current(view_,token_));
    Reset();if(!allowed_(request->GetURL())) return RV_CANCEL;
    if(!chain_allowed || !service_ || !Source(browser,frame) || !ResourceType(request->GetResourceType())) return RV_CONTINUE;
    token_=service_->Snapshot(view_);request_=Request(request);
    eligible_=service_->Current(view_,token_) && gbrowser::cache::Eligible(request_);
    if(!eligible_) return RV_CONTINUE;
    if(service_->Lookup(request_.url,[self=CefRefPtr<Handler>(this),browser,frame,request,callback](std::optional<Entry> entry) {
      if(!self->service_->Authority(self->view_,self->token_) || !Source(browser,frame)) {callback->Cancel();return;}
      if(self->service_->Current(self->view_,self->token_) && gbrowser::cache::Eligible(Request(request)) &&
          entry && entry->url==request->GetURL().ToString() && !gbrowser::cache::ReplayHeaders(*entry,Now()).empty() && self->service_->AcquireReplay())
        self->replay_=std::shared_ptr<Entry>(new Entry(std::move(*entry)),[service=self->service_](Entry* value){delete value;service->ReleaseReplay();});
      callback->Continue();
    })) return RV_CONTINUE_ASYNC;
    return RV_CONTINUE;
  }
  CefRefPtr<CefResourceHandler> GetResourceHandler(CefRefPtr<CefBrowser> browser,CefRefPtr<CefFrame> frame,CefRefPtr<CefRequest> request) override {
    if(eligible_ && (!service_->Authority(view_,token_) || !Source(browser,frame))) return new Rejected;
    if(replay_ && service_->Current(view_,token_) && Source(browser,frame) && gbrowser::cache::Eligible(Request(request)) && request->GetURL()==replay_->url &&
        !gbrowser::cache::ReplayHeaders(*replay_,Now()).empty())
      return new Replay(service_,view_,token_,replay_);
    replay_.reset();return fallback_?fallback_(request):nullptr;
  }
  CefRefPtr<CefResponseFilter> GetResourceResponseFilter(CefRefPtr<CefBrowser> browser,CefRefPtr<CefFrame> frame,CefRefPtr<CefRequest> request,CefRefPtr<CefResponse> response) override {
    if(replay_ || body_ || !eligible_ || !service_->Current(view_,token_) || !Source(browser,frame) || request->GetURL()!=request_.url) return nullptr;
    CefResponse::HeaderMap map;response->GetHeaderMap(map);gbrowser::cache::Headers headers;
    for(const auto& [name,value]:map) headers.emplace_back(name,value);
    auto entry=AdmitCache(Request(request),response->GetStatus(),headers,Now());
    if(!entry || !service_->AcquireBody()) return nullptr;
    body_=std::shared_ptr<Body>(new Body,[service=service_](Body* value){delete value;service->ReleaseBody();});
    body_->entry=std::move(*entry);return new BodyFilter(body_);
  }
  void OnResourceLoadComplete(CefRefPtr<CefBrowser> browser,CefRefPtr<CefFrame> frame,CefRefPtr<CefRequest>,CefRefPtr<CefResponse>,URLRequestStatus status,int64_t received) override {
    if(service_ && status==UR_SUCCESS && service_->Current(view_,token_) && Source(browser,frame)) {
      if(replay_ && received>=0 && static_cast<size_t>(received)==replay_->body.size()) service_->Hit(*replay_);
      if(body_ && body_->valid && body_->entry.body.size()==body_->entry.expected_length && received>=0 &&
          static_cast<size_t>(received)==body_->entry.expected_length) service_->Store(std::move(body_->entry));
    }
    Reset();
  }
 private:
  void Reset() {body_.reset();replay_.reset();eligible_=false;}
  // Completion runs on IO, including aborts; body lease release is also safe at destruction.
  ~Handler() override {Reset();}
  std::shared_ptr<Service> service_;std::shared_ptr<View> view_;Token token_;gbrowser::cache::Request request_;
  std::function<bool(const std::string&)> allowed_;Fallback fallback_;bool eligible_=false,started_=false;
  std::shared_ptr<Entry> replay_;std::shared_ptr<Body> body_;
  IMPLEMENT_REFCOUNTING(Handler);
};
}
CefRefPtr<CefResourceRequestHandler> RequestHandler(std::shared_ptr<Service> service,std::shared_ptr<View> view,
    std::function<bool(const std::string&)> allowed,Fallback fallback) {
  return new Handler(std::move(service),std::move(view),std::move(allowed),std::move(fallback));
}
}
