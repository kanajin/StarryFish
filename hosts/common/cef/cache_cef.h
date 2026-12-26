#pragma once
#include "cache_worker.h"
#include "include/cef_resource_request_handler.h"
#include <atomic>
#include <map>
namespace starryfish::posix::cache {
// UI changes authority; IO and resource threads only read these values.
struct View {std::atomic<uint64_t> epoch{1};std::atomic<bool> allowed{false};};
struct Token {uint64_t view=0,network=0,cache=0;};
class Service : public std::enable_shared_from_this<Service> {
 public:
  static std::shared_ptr<Service> Create(std::shared_ptr<PrivateDirectory> root);
  void Enable(bool enabled);
  bool enabled() const {return enabled_;}
  void Network(bool ready);
  bool Shutdown(); // UI polls until worker and IO callbacks are drained.
  void Clear(std::function<void(bool)> done); // completion on UI
  WorkerStats stats() {return worker_->stats();}
  uint64_t hits() const {return hits_;}
  Token Snapshot(const std::shared_ptr<View>& view) const;
  bool Authority(const std::shared_ptr<View>& view,Token token) const;
  bool Current(const std::shared_ptr<View>& view,Token token) const;
  // The following methods run on CEF IO only.
  bool Lookup(std::string url,std::function<void(std::optional<Entry>)> done);
  void Store(Entry entry);
  void Hit(const Entry& entry);
  bool AcquireReplay();
  void ReleaseReplay();
  bool AcquireBody();
  void ReleaseBody();
 private:
  void Drain();
  void Finish(uint64_t id,std::optional<Entry> entry);
  void ClearResult(bool success);
  std::unique_ptr<Worker> worker_;
  std::atomic<bool> ready_{false},enabled_{true},network_{false},clearing_{false},stopping_{false},io_stopped_{false};
  std::atomic<uint64_t> network_epoch_{1},cache_epoch_{1},hits_{0};
  uint64_t serial_=0,clear_id_=0;
  std::atomic<size_t> bodies_{0},replays_{0};
  std::map<uint64_t,std::function<void(std::optional<Entry>)>> lookups_;
  std::function<void(bool)> clear_done_;
};
using Fallback=std::function<CefRefPtr<CefResourceHandler>(CefRefPtr<CefRequest>)>;
CefRefPtr<CefResourceRequestHandler> RequestHandler(std::shared_ptr<Service> service,std::shared_ptr<View> view,
    std::function<bool(const std::string&)> resource_allowed,Fallback fallback={});
}
