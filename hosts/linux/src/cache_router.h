#pragma once
#include "cache_cef.h"
#include "gbf_policy.h"
#include <map>
#include <mutex>

namespace starryfish::linux_host {
namespace cache = posix::cache;
// The browser client is shared by tabs, so the IO thread resolves a retained
// view token by browser ID. It must never access the UI's tab vector.
class CacheRouter {
 public:
  void Start(std::shared_ptr<cache::Service> service) {
    std::lock_guard<std::mutex> lock(mutex_);
    service_ = std::move(service);
  }
  void Update(int id, bool allowed, bool navigation = false) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!service_) return;
    auto& view = views_[id];
    if (!view) view = std::make_shared<cache::View>();
    if (navigation || view->allowed != allowed) {
      view->allowed = false;
      ++view->epoch;
      view->allowed = allowed;
    }
  }
  void Remove(int id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = views_.find(id);
    if (it == views_.end()) return;
    it->second->allowed = false;
    ++it->second->epoch;
    views_.erase(it);
  }
  CefRefPtr<CefResourceRequestHandler> Handler(int id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = views_.find(id);
    if (!service_ || !service_->enabled() || it == views_.end() || !it->second->allowed) return nullptr;
    // Chromium retains normal request policy. The shared handler independently
    // checks document, resource type, URL, request and response on every hit.
    return cache::RequestHandler(service_, it->second, [](const std::string&) { return true; });
  }
 private:
  std::mutex mutex_;
  std::map<int, std::shared_ptr<cache::View>> views_;
  std::shared_ptr<cache::Service> service_;
};
}  // namespace starryfish::linux_host
