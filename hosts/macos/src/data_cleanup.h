#pragma once
#include "component_store.h"
#include <functional>

namespace starryfish::mac {
struct CleanupResult {
  bool complete=false, started=false, request_verified=false;
  std::filesystem::path retained;
  std::vector<std::filesystem::path> remaining;
};
enum class CleanupPoint { Prepared, JournalPrepared, Detached, FileRemoved, PayloadRemoved, RootCommitted, TransactionCommitted, RequestReady, CancelCommitted, CancelJournalRemoved, CancelRecordRemoved };
// A private request binds the confirmed roots to their observed identities.
std::filesystem::path PrepareCleanupRequest(const PrivateDirectory& root,const PrivateDirectory& cache);
CleanupResult CompleteCleanupRequest(const std::filesystem::path& request,
    const std::filesystem::path& expected_root,const std::filesystem::path& expected_cache,
    const std::function<void(CleanupPoint)>& checkpoint={});
CleanupResult CancelUnstartedCleanup(const std::filesystem::path& request,
    const std::filesystem::path& expected_root,const std::filesystem::path& expected_cache,
    const std::function<void(CleanupPoint)>& checkpoint={});
bool IsCleanupRequest(const std::filesystem::path& path);
void PrepareCleanupRetry(const std::filesystem::path& path,const std::filesystem::path& expected_root,const std::filesystem::path& expected_cache);
// Only validates/resumes one isolated remnant, never adopts an active data root.
CleanupResult ResumeCleanup(const std::filesystem::path& remnant,
    const std::function<void(CleanupPoint)>& checkpoint={});
std::vector<std::filesystem::path> FindCleanupRemnants(const PrivateDirectory& parent);
// User-confirmed, after CefShutdown and cache worker shutdown only. The held
// catalogue and component store exclude other cooperative application writers.
// Does not touch the app bundle, downloaded files or shared keychain entries.
// Failure after detachment leaves the remaining private tree at retained.
CleanupResult CleanupClosedData(const std::shared_ptr<PrivateDirectory>& root,
    const ProfileStore& profiles, const ComponentStore* components,
    const std::shared_ptr<PrivateDirectory>& cache,
    const std::function<void(CleanupPoint)>& checkpoint={});
}
