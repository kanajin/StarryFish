#import <Cocoa/Cocoa.h>
#include <CommonCrypto/CommonDigest.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include "include/cef_application_mac.h"
#include "include/wrapper/cef_helpers.h"
#include "include/wrapper/cef_library_loader.h"
#include "probe.h"
#include "local_store.h"
#include "storage_guard_probe.h"
#include "indexed_db_probe.h"
#include "bundled_extensions.h"
@interface StarryFishP0Application : NSApplication <CefAppProtocol> {
  BOOL handling_;
}
@end
@implementation StarryFishP0Application
- (BOOL)isHandlingSendEvent { return handling_; }
- (void)setHandlingSendEvent:(BOOL)value { handling_ = value; }
- (void)sendEvent:(NSEvent*)event {
  CefScopedSendingEvent scope;
  [super sendEvent:event];
}
- (void)terminate:(id)sender { CloseProbe(); CloseStorageGuardProbe(); CloseIndexedDbProbe(); }
@end
bool NativeWindowIsVisible(void* handle) {
  id object = (__bridge id)handle;
  NSWindow* window = [object isKindOfClass:[NSWindow class]] ? object :
    ([object isKindOfClass:[NSView class]] ? [object window] : nil);
  return window != nil && [window isVisible];
}
static std::string ProbeExtensionId(const std::string& extension) {
  if (std::filesystem::path(extension).filename()=="zeroomega") return starryfish::mac::kZeroOmegaId;
  unsigned char digest[CC_SHA256_DIGEST_LENGTH]; CC_SHA256(extension.data(), static_cast<CC_LONG>(extension.size()), digest);
  std::string id; for (int i = 0; i < 16; ++i) { id += 'a' + (digest[i] >> 4); id += 'a' + (digest[i] & 15); } return id;
}
int main(int argc, char** argv) {
  // P0 takes only a fresh private test root and a loopback fixture port.
  // Chromium switches are not accepted from the command line.
  if (argc != 4) { std::cerr << "Use python3 hosts/macos/p0.py\n"; return 2; }
  const std::filesystem::path root(argv[1]);
  const std::string phase(argv[3]);
  const bool storage_guard = phase == "guard-control" || phase == "guard-fresh" || phase == "guard-resume" || phase == "guard-restored" || phase == "guard-restored-resume";
  const bool omega_component=phase=="omega-component" || phase=="omega-component-resume";
  const bool indexed = phase == "indexed-seed" || phase == "indexed-resume" || phase == "indexed-copy" || phase == "indexed-omega-copy" || phase == "indexed-omega-restore" || phase == "indexed-omega-verify" || omega_component;
  if (phase != "fresh" && phase != "resume" && phase != "local-restored" && phase != "cookie-restored" && phase != "cookie-bootstrap" && !storage_guard && !indexed) return 2;
  std::shared_ptr<starryfish::mac::PrivateDirectory> held_root;
  constexpr char identity[] = "StarryFish synthetic P0 mock-keychain v2";
  try {
    held_root = std::make_shared<starryfish::mac::PrivateDirectory>(root);
    const std::string marker = storage_guard ? "StarryFish synthetic storage guard mock-keychain v1\n" : indexed ? "StarryFish synthetic IndexedDB mock-keychain v1\n" : std::string(identity, sizeof(identity));
    if (phase == "fresh" || phase == "guard-control" || phase == "guard-fresh" || phase == "cookie-bootstrap" || phase == "indexed-seed") {
      if (!held_root->Empty()) return 2;
      held_root->CreateFile("starryfish-p0-synthetic", marker);
    } else if (held_root->Read("starryfish-p0-synthetic") != marker) return 2;
    if (phase == "indexed-copy" || phase == "indexed-omega-copy") {
      auto names=held_root->Entries(); std::sort(names.begin(),names.end());
      if (names!=std::vector<std::string>{"Default","indexeddb-clone-ready",phase=="indexed-omega-copy" ? "source-extension-key" : "source-extension-path","starryfish-p0-synthetic"} ||
          held_root->Read("indexeddb-clone-ready")!=(phase=="indexed-omega-copy" ? "StarryFish synthetic ZeroOmega IndexedDB clone v1\n" : "StarryFish synthetic IndexedDB clone v1\n")) return 2;
      starryfish::mac::PrivateDirectory browser(root/"Default"),database(root/"Default/IndexedDB");
      if (browser.Entries()!=std::vector<std::string>{"IndexedDB"} || database.Empty()) return 2;
    }
    if (phase=="indexed-omega-restore") {
      auto names=held_root->Entries(); std::sort(names.begin(),names.end());
      if (names!=std::vector<std::string>{"indexeddb-logical-ready","source-extension-key","starryfish-p0-synthetic","zeroomega-logical-image"} ||
          held_root->Read("indexeddb-logical-ready")!="StarryFish synthetic ZeroOmega logical image v1\n") return 2;
    }
    if (phase=="indexed-omega-verify" && (held_root->Read("indexeddb-logical-ready")!="StarryFish synthetic ZeroOmega logical image v1\n" ||
        held_root->Read("indexeddb-logical-restored")!="StarryFish synthetic ZeroOmega logical restored v1\n")) return 2;
    if (omega_component && (held_root->Read("indexeddb-logical-ready")!="StarryFish synthetic ZeroOmega logical image v1\n" ||
        held_root->Read("indexeddb-logical-restored")!="StarryFish synthetic ZeroOmega logical restored v1\n" ||
        held_root->Read("zeroomega-storage-restored")!="StarryFish synthetic ZeroOmega storage restored v1\n")) return 2;
    if (phase == "local-restored") {
      auto names = held_root->Entries(); std::sort(names.begin(), names.end());
      if (names != std::vector<std::string>{"Default", "local-storage-restored", "starryfish-p0-synthetic"} ||
          held_root->Read("local-storage-restored") != "StarryFish synthetic logical storage restore v1\n") return 2;
      starryfish::mac::PrivateDirectory browser(root / "Default"), local(root / "Default/Local Storage"), database(root / "Default/Local Storage/leveldb");
      if (browser.Entries() != std::vector<std::string>{"Local Storage"} || local.Entries() != std::vector<std::string>{"leveldb"} || database.Empty()) return 2;
    }
    if (phase == "cookie-restored") {
      if (held_root->Read("cookie-bootstrap-ready") != "StarryFish synthetic empty Cookie bootstrap v1\n" ||
          held_root->Read("cookie-storage-restored") != "StarryFish synthetic logical Cookie restore v1\n") return 2;
      starryfish::mac::PrivateDirectory empty(root / "cookie-bootstrap-empty");
      if (empty.Empty()) return 2;
      starryfish::mac::PrivateDirectory browser(root / "Default"); struct stat cookies{};
      if (fstatat(browser.fd(),"Cookies",&cookies,AT_SYMLINK_NOFOLLOW) ||
          !S_ISREG(cookies.st_mode) || cookies.st_nlink != 1 || cookies.st_uid != getuid() || (cookies.st_mode & 077) || cookies.st_size < 100 || cookies.st_size > 64*1024*1024) return 2;
    }
    if (phase == "guard-restored" || phase == "guard-restored-resume") {
      if (held_root->Read("extension-storage-restored") != "StarryFish synthetic extension logical restore v1\n") return 2;
      if (phase == "guard-restored") {
        auto names = held_root->Entries(); std::sort(names.begin(), names.end());
        if (names != std::vector<std::string>{"Default", "GuardExtension", "extension-storage-restored", "starryfish-p0-synthetic"}) return 2;
        const auto id = ProbeExtensionId((root / "GuardExtension").string());
        starryfish::mac::PrivateDirectory browser(root / "Default"), settings(root / "Default/Local Extension Settings"), database(settings.path() / id);
        if (browser.Entries() != std::vector<std::string>{"Local Extension Settings"} || settings.Entries() != std::vector<std::string>{id} || database.Empty()) return 2;
      }
    }
  } catch (...) { return 2; }
  const std::string port(argv[2]);
  if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != port.npos) return 2;
  const auto number = std::stoi(port);
  if (number < 1024 || number > 65535) return 2;
  if (storage_guard) {
    try { PrepareStorageGuardFixture(*held_root, port, phase != "guard-control" && phase != "guard-fresh"); } catch (...) { return 2; }
  }
  umask(0077);
  CefScopedLibraryLoader library;
  if (!library.LoadInMain()) return 3;
  @autoreleasepool {
    [StarryFishP0Application sharedApplication];
    const std::string resources([[[NSBundle mainBundle] resourcePath] UTF8String]);
    const std::string extension = storage_guard ? (root / "GuardExtension").string() : indexed && !omega_component ? (root/"IndexedExtension").string() : resources + "/zeroomega";
    std::string id;
    try {
      if (omega_component && held_root->Read("source-extension-key")!=starryfish::mac::kZeroOmegaKey) return 2;
      id = indexed && !omega_component ? PrepareIndexedDbFixture(*held_root,port,phase) : ProbeExtensionId(extension);
    } catch (...) { return 2; }
    std::ifstream input(resources + "/probe.js");
    const std::string script((std::istreambuf_iterator<char>(input)), {});
    if (script.empty()) return 2;
    CefSettings settings;
    settings.command_line_args_disabled = true;
    settings.log_severity = LOGSEVERITY_DISABLE;
    settings.persist_session_cookies = phase == "cookie-restored" || phase == "cookie-bootstrap";
    CefString(&settings.root_cache_path) = root.string();
    CefString(&settings.cache_path) = (root / "Default").string();
    const auto downloads = "Downloads-" + phase;
    try { if (phase != "cookie-bootstrap" && !indexed) held_root->CreateChild(downloads); } catch (...) { return 2; }
    CefRefPtr<CefApp> app;
    try { app = storage_guard ? MakeStorageGuardProbe(extension, id, phase == "guard-fresh" || phase == "guard-resume") :
      indexed ? MakeIndexedDbProbe(extension,id,omega_component || phase.starts_with("indexed-omega-") ? -1 : phase == "indexed-seed" ? 1 : 2,held_root,phase) :
      MakeProbe(extension, id, phase, "http://fixture.starryfish.invalid:" + port, "function(origin) { return (" + script + ")(origin,\"" + (phase == "local-restored" || phase == "cookie-restored" ? "fresh" : phase) + "\"); }", (root / downloads).string());
    } catch (...) { return 2; }
    std::cout << "P0 initializing=1" << std::endl;
    try { held_root->Verify(); } catch (...) { return 2; }
    if (!CefInitialize(CefMainArgs(argc, argv), settings, app, nullptr)) return CefGetExitCode();
    std::cout << "P0 initialized=1" << std::endl;
    CefRunMessageLoop();
    if (indexed) std::cout<<"IDB loop_ended=1"<<std::endl;
    app = nullptr;
    if (indexed) std::cout<<"IDB shutdown_begin=1"<<std::endl;
    CefShutdown();
    if (phase=="indexed-omega-restore" && IndexedDbProbeExitCode()==0) {
      try { held_root->CreateFile("indexeddb-logical-restored","StarryFish synthetic ZeroOmega logical restored v1\n"); } catch (...) { return 2; }
    }
    if (phase == "cookie-bootstrap") {
      try { held_root->CreateFile("cookie-bootstrap-ready", "StarryFish synthetic empty Cookie bootstrap v1\n"); } catch (...) { return 2; }
    }
    try { held_root->Verify(); } catch (...) { return 2; }
    std::cout << "P0 shutdown_clean=1" << std::endl;
  }
  return storage_guard ? StorageGuardExitCode() : indexed ? IndexedDbProbeExitCode() : ProbeExitCode();
}
