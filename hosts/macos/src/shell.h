#pragma once
#include "local_store.h"
#include "page_settings.h"
#include "component_store.h"
#include "include/cef_app.h"
#include <string>
namespace starryfish::mac {
struct ShellOptions {
  std::string resources, home, fixture_origin;
  std::shared_ptr<PrivateDirectory> root, browser_root, cache_root, settings_root;
  std::shared_ptr<ProfileStore> profiles;
  PageSettings scripts;
  std::shared_ptr<ComponentStore> components;
  std::array<std::filesystem::path,2> helper_sources;
  HelperAssets helper_assets;
  std::string tarou_tree;
  bool CompactTarouStatus() const {
    // Expanded files of the Tarou 3.7.1 ZIP pinned in tools/fetch_dependencies.py.
    // A version string or a local installation receipt alone is insufficient.
    return !helper_sources[0].empty() &&
           tarou_tree == "6e524626b55985d934f4f06510a488ca675dd1e0bec76d20674739d73957d248";
  }
  bool smoke = false, smoke_resume = false, smoke_uncertain = false, proxy_setup = false;
#ifdef STARRYFISH_SHELL_SMOKE
  bool login_fixture=false;
  int cleanup_fixture=0;
  std::filesystem::path cleanup_retry_request;
  int dual_fixture=0;
  std::shared_ptr<PrivateDirectory> helper_fixture;
  bool helpers_installed=false;
  bool helper_storage_resume=false;
  bool helper_failure_fixture=false;
  bool helper_restored_fixture=false;
#endif
};
CefRefPtr<CefApp> MakeShell(ShellOptions options);
void CloseShell();
bool ShellNativeEvent(void* event);
bool ShellRestartRequested();
struct ExportRequest;
std::shared_ptr<ExportRequest> TakeShellExport();
class PreparedUpdate;
std::shared_ptr<PreparedUpdate> TakeShellUpdate();
bool ShellCleanupRequested();
bool ShellCleanupCancellationRequested();
std::filesystem::path ShellCleanupRemnant();
int ShellExitCode();
}
