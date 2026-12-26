#pragma once
#include "component_package.h"
#include "local_store.h"
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>

namespace starryfish::mac {
using HelperAssets=std::array<std::set<std::string>,2>;
class ComponentStore {
 public:
  // Checkpoints allow interruption checks at durable transaction boundaries.
  enum class Checkpoint { Prepared, Exchanged, Selected, PreviousRecorded };
  explicit ComponentStore(std::shared_ptr<PrivateDirectory> application,
                          std::function<void(Checkpoint)> checkpoint={});
  ~ComponentStore();
  ComponentStore(const ComponentStore&)=delete;
  ComponentStore& operator=(const ComponentStore&)=delete;
  void PrepareLocalPair(const std::array<std::filesystem::path,2>& archives);
  // Optional diagnostic provenance is bound to the generation hash. It never
  // grants loading rights or replaces the archive/runtime validation.
  // An identical validated pair and provenance leaves the current state intact.
  void PrepareArchiveBytes(const std::array<std::string,2>& archives,const std::string& source_record={});
  std::string InstalledTarouVersion() const;
  void PrepareTarouUpdate(const std::string& archive, const std::string& source_record);
  std::optional<std::array<std::string,2>> PreviousVersions() const;
  // Prepare a verified retained pair; replacement still requires a full restart.
  void PreparePreviousPair();
  // Must run before CEF initialization, never while any component is loaded.
  // Recovers only a transaction whose observed old/new identities prove it.
  void ApplyPendingBeforeBrowserStart();
  std::array<std::filesystem::path,2> CurrentPaths(HelperAssets* assets=nullptr,
                                                  std::string* tarou_tree=nullptr) const;
  bool pending() const;
  // Validate every retained immutable generation before explicit data removal.
  void CheckCleanup(const PrivateDirectory& application) const;
 private:
  void Verify() const;
  std::shared_ptr<PrivateDirectory> PreviousPair() const;
  std::shared_ptr<PrivateDirectory> root_;
  std::unique_ptr<AtomicState> selection_,pending_,previous_;
  std::function<void(Checkpoint)> checkpoint_;
  int lock_=-1;
  uint64_t device_=0,inode_=0;
};
}
