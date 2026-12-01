#pragma once
#include "local_store.h"
#include <functional>
#include <memory>

namespace starryfish::mac {
// One trusted legacy IndexedDB LevelDB + optional external Blob family.
// Dedicated closed-host reader only. Caller must retain catalogue exclusion
// and establish complete host shutdown; LOCK alone is not that proof.
// Owns a bounded/wiped physical image and the original DB LOCK until destroyed.
// No comparator/V8/schema decoding, credential projection or capture lease.
class ClosedIndexedDbImage {
 public:
  ClosedIndexedDbImage(const PrivateDirectory& indexed_directory,const std::string& database_leaf);
  ~ClosedIndexedDbImage();
  ClosedIndexedDbImage(const ClosedIndexedDbImage&)=delete;
  ClosedIndexedDbImage& operator=(const ClosedIndexedDbImage&)=delete;
  void Check() const;
  // Only a fresh disposable engine-read image; never published profile data.
  // Rejects overlap/existing destinations. Source changes poison this object.
  // Once creation starts, failures retain evidence and return Unknown.
  void CopyTo(const PrivateDirectory& parent,const std::string& leaf,
              const std::function<void()>& after_file={}) const;
 private:
  struct Platform;
  std::unique_ptr<Platform> platform_;
};
}
