#pragma once
#include "local_store.h"
#include "static_cache_policy.h"
#include <map>
namespace starryfish::mac::cache {
using gbrowser::cache::Entry;
struct Stats {uint64_t misses=0,writes=0,bytes=0,files=0,errors=0;bool available=false;};
uint64_t Now();
std::string Digest(const std::string& bytes);
// A single worker owns this object. All files stay in one pinned, locked directory.
class DiskCache {
 public:
  explicit DiskCache(std::shared_ptr<PrivateDirectory> root,uint64_t limit=gbrowser::cache::kDiskLimit,uint64_t now=Now());
  ~DiskCache();
  DiskCache(const DiskCache&)=delete;
  DiskCache& operator=(const DiskCache&)=delete;
  std::optional<Entry> Lookup(const std::string& url,uint64_t now);
  void Store(const Entry&,uint64_t now);
  void Hit(const std::string& url,uint64_t generation,uint64_t now);
  void PurgeIdle(uint64_t now);
  void Clear();
  Stats stats() const {return stats_;}
 private:
  struct Item {uint64_t size,used,generation,device,inode;};
  void Verify() const;
  void Remove(const std::string& key);
  void Trim(uint64_t incoming);
  std::shared_ptr<PrivateDirectory> root_;
  std::map<std::string,Item> items_;
  uint64_t limit_,generation_=0;
  Stats stats_;
  int lock_=-1;
};
}
