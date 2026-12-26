#pragma once
#include <chrono>
#include <optional>
#include <string>

namespace starryfish::posix {
// One request per connection, polled on the CEF UI thread. No worker owns a
// browser handle. Slow and abandoned peers have a bounded lifetime.
class ModelSocket {
 public:
  ModelSocket();
  ~ModelSocket();
  ModelSocket(const ModelSocket&) = delete;
  ModelSocket& operator=(const ModelSocket&) = delete;
  std::optional<std::string> Poll();
  void Reply(std::string response);
  bool Waiting() const { return awaiting_; }
  const std::string& Path() const { return path_; }
 private:
  void Drop();
  void Close();
  std::string directory_, path_, request_, output_;
  std::chrono::steady_clock::time_point deadline_;
  int listener_ = -1, client_ = -1;
  size_t offset_ = 0;
  bool awaiting_ = false;
};
}
