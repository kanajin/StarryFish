#import <Cocoa/Cocoa.h>
#include "shell.h"
#include "profile_transfer.h"
#include "product_update.h"
#include "data_cleanup.h"
#ifdef STARRYFISH_SHELL_SMOKE
#include "../checks/fixture_fingerprint.h"
#endif
#include "proxy_state.h"
#include "gbf_policy.h"
#include "capture_host.h"
#include "include/cef_application_mac.h"
#include "include/wrapper/cef_helpers.h"
#include "include/wrapper/cef_library_loader.h"
#include <sys/stat.h>
#include <spawn.h>
#include <iostream>
#include <charconv>
#include <cstring>
#include <algorithm>
extern char** environ;
@interface StarryFishApplication : NSApplication <CefAppProtocol> { BOOL handling_; }
@end
@implementation StarryFishApplication
- (BOOL)isHandlingSendEvent { return handling_; }
- (void)setHandlingSendEvent:(BOOL)value { handling_ = value; }
- (void)sendEvent:(NSEvent*)event {
  CefScopedSendingEvent scope;
  if(!starryfish::mac::ShellNativeEvent((__bridge void*)event)) [super sendEvent:event];
}
- (void)terminate:(id)sender { starryfish::mac::CloseShell(); }
@end
int main(int argc, char** argv) {
  using namespace starryfish::mac;
  umask(0077);
  @autoreleasepool {
#ifndef STARRYFISH_SHELL_SMOKE
    if (argc==2 && std::strcmp(argv[1],"--export-closed-settings")==0) return InteractiveExportReader();
    // MCP mode must return before opening a profile, loading CEF or creating NSApplication.
    if(argc==4 && std::strcmp(argv[1],"--capture-mcp")==0 && std::strcmp(argv[2],"--browser-pid")==0) {
      int pid=0;const auto end=argv[3]+std::strlen(argv[3]);
      const auto parsed=std::from_chars(argv[3],end,pid);
      if(parsed.ec!=std::errc{} || parsed.ptr!=end || pid<=0) return 2;
      return RunCaptureMcp(pid);
    }
#endif
    if(argc==3 && (std::strcmp(argv[1],"--cleanup-child")==0 || std::strcmp(argv[1],"--cancel-cleanup-child")==0)){
      const bool cancel_preparation=std::strcmp(argv[1],"--cancel-cleanup-child")==0;
      std::filesystem::path expected_root,expected_cache;const std::filesystem::path request(argv[2]);
#ifdef STARRYFISH_SHELL_SMOKE
      try{PrivateDirectory parent(request.parent_path());if(parent.Read("cleanup-fixture")!="StarryFish synthetic cleanup v1\n" || parent.Read("neighbor")!="synthetic neighbor\n")return 2;}catch(...){return 2;}
      expected_root=request.parent_path()/"application";expected_cache=request.parent_path()/"cache";
#else
      auto support=[[NSFileManager defaultManager] URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask];
      auto caches=[[NSFileManager defaultManager] URLsForDirectory:NSCachesDirectory inDomains:NSUserDomainMask];
      if(!support.count || !caches.count)return 2;
      expected_root=std::filesystem::path(support.firstObject.fileSystemRepresentation)/"StarryFish";
      expected_cache=std::filesystem::path(caches.firstObject.fileSystemRepresentation)/"StarryFish/Static-v1";
#endif
      #ifdef STARRYFISH_SHELL_SMOKE
      std::optional<std::array<std::string,2>> new_trees;
      const auto operation=cancel_preparation?CancelUnstartedCleanup:CompleteCleanupRequest;
      const auto removed=operation(request,expected_root,expected_cache,[&](CleanupPoint point){
        if(point==CleanupPoint::RequestReady){PrivateDirectory parent(request.parent_path());if(parent.Read("cleanup-retry-fixture")=="StarryFish synthetic retry v1\n" || parent.Read("cleanup-maintenance-fixture")=="StarryFish synthetic maintenance v1\n")new_trees=std::array<std::string,2>{FixtureFingerprint(expected_root),FixtureFingerprint(expected_cache)};}
        if(point==CleanupPoint::JournalPrepared){PrivateDirectory parent(request.parent_path());if(parent.Read("cleanup-interrupt")=="prepared\n"){std::cout<<"CLEANUP preparation_interrupted=1"<<std::endl;_exit(74);}}
        if(point==CleanupPoint::RootCommitted){PrivateDirectory parent(request.parent_path());if(parent.Read("cleanup-interrupt")=="root0\n"){std::cout<<"CLEANUP interrupted=1"<<std::endl;_exit(73);}}
      });
      if(new_trees)std::cout<<(cancel_preparation?"CLEANUP source_trees_unchanged=":"CLEANUP new_trees_unchanged=")<<((*new_trees)[0]==FixtureFingerprint(expected_root) && (*new_trees)[1]==FixtureFingerprint(expected_cache))<<std::endl;
#else
      const auto removed=cancel_preparation?CancelUnstartedCleanup(request,expected_root,expected_cache):CompleteCleanupRequest(request,expected_root,expected_cache);
#endif
      if(!removed.request_verified)return 2;
#ifdef STARRYFISH_SHELL_SMOKE
      std::cout<<"CLEANUP complete="<<removed.complete<<"\nCLEANUP started="<<removed.started<<"\nCLEANUP helper_exit="<<(removed.complete?0:2)<<std::endl;
#endif
      [NSApplication sharedApplication];NSAlert* alert=[[[NSAlert alloc] init] autorelease];
      alert.messageText=cancel_preparation?(removed.complete?@"准备记录已撤销，资料和缓存已保留":@"准备记录未能完整撤销"):(removed.complete?@"原清理请求已完成":@"应用数据未能完整清理");
      if(!removed.complete){NSMutableString* detail=[NSMutableString stringWithString:@"已保留未完成的内容。请通过清理恢复入口处理隔离残留，或检查以下目录："];for(const auto& path:removed.remaining)[detail appendFormat:@"\n%s",path.c_str()];alert.informativeText=detail;}
      [alert addButtonWithTitle:@"好"];
#ifdef STARRYFISH_SHELL_SMOKE
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW,100*NSEC_PER_MSEC),dispatch_get_main_queue(),^{[alert.buttons.firstObject performClick:nil];});
#endif
      [alert runModal];return removed.complete?0:2;
    }
    ShellOptions options;
    try {
#ifdef STARRYFISH_SHELL_SMOKE
      if (argc != 4 && argc != 5) return 2;
      const std::string phase(argv[3]);
      options.cleanup_fixture=phase=="cleanup"?1:phase=="cleanup-refuse"?2:phase=="cleanup-cancel"?3:phase=="cleanup-stay"?4:phase=="cleanup-other-stay"?5:phase=="cleanup-recover"?6:phase=="cleanup-ui-retry"?7:phase=="cleanup-ui-retry-cancel"?8:phase=="cleanup-ui-retry-stay"?9:phase=="cleanup-prepare"?10:phase=="cleanup-ui-abandon"?11:phase=="cleanup-ui-abandon-cancel"?12:phase=="cleanup-ui-abandon-stay"?13:0;
      const int dual=phase=="dual-fresh"?1:phase=="dual-resume"?2:phase=="dual-deferred"?3:phase=="dual-error"?4:0;
      const bool helpers=phase=="helpers" || phase=="helpers-installed" || phase=="helpers-resume" || phase=="helpers-failed" || phase=="helpers-restored";
      if(helpers ? argc!=5 : argc!=4 || (!options.cleanup_fixture && !dual && phase!="fresh" && phase!="resume" && phase!="uncertain" && phase!="login")) return 2;
      const std::string port(argv[2]);
      if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != port.npos ||
          std::stoi(port) < 1024 || std::stoi(port) > 65535) return 2;
      options.root = std::make_shared<PrivateDirectory>(argv[1]);
      constexpr char synthetic_marker[]="StarryFish shell mock-keychain v1\n";
      if(options.cleanup_fixture>=11){if(options.root->Read("owner")!="StarryFish macOS profiles v1\n")return 2;}
      else if(phase=="fresh" || phase=="helpers" || phase=="login" || options.cleanup_fixture || dual==1 ? !options.root->Empty() : options.root->Read("shell-synthetic")!=synthetic_marker) return 2;
      if(options.cleanup_fixture){
        PrivateDirectory parent(options.root->path().parent_path());
        auto names=parent.Entries();std::sort(names.begin(),names.end());
        if(options.root->path().filename()!="application" || parent.Read("cleanup-fixture")!="StarryFish synthetic cleanup v1\n" || parent.Read("neighbor")!="synthetic neighbor\n")return 2;
        if(options.cleanup_fixture<7 || options.cleanup_fixture==10){if(names!=std::vector<std::string>{"application","cleanup-fixture","neighbor"})return 2;}
        else {
          const bool maintenance=options.cleanup_fixture>=11;
          if(parent.Read(maintenance?"cleanup-maintenance-fixture":"cleanup-retry-fixture")!=(maintenance?"StarryFish synthetic maintenance v1\n":"StarryFish synthetic retry v1\n"))return 2;
          std::vector<std::string> expected{"application","cleanup-fixture",maintenance?"cleanup-maintenance-fixture":"cleanup-retry-fixture","neighbor","synthetic-cef.log"};
          if(maintenance){PrivateDirectory cache(parent.path()/"cache");if(cache.Read("owner")!="StarryFish macOS public static cache v1\n")return 2;expected.push_back("cache");}
          for(const auto& name:names)if(IsCleanupRequest(parent.path()/name)){if(!options.cleanup_retry_request.empty())return 2;options.cleanup_retry_request=parent.path()/name;}
          if(options.cleanup_retry_request.empty())return 2;PrivateDirectory request(options.cleanup_retry_request);
          const auto approved=request.Read("request");if(!approved || approved->rfind("SF-MAC-CLEANUP-REQUEST-1\n",0)!=0)return 2;
          if(maintenance){auto entries=request.Entries();std::sort(entries.begin(),entries.end());if(entries!=std::vector<std::string>{"request","transaction"})return 2;}
          else if(request.Read("root0.done")!=request.Read("root0.detached") || !request.Read("root0.done") || !request.Read("root1.detached") || request.Read("root1.done"))return 2;
          const auto transaction=request.Read("transaction",64*1024*1024);if(!transaction || transaction->rfind("SF-MAC-CLEANUP-TRANSACTION-1\n"+HelperDigest(*approved)+'\n',0)!=0)return 2;
          expected.push_back(options.cleanup_retry_request.filename().string());
          for(int index=0;index<2;++index){const auto journal="StarryFish-cleanup-"+HelperDigest(options.cleanup_retry_request.filename().string()+":"+std::to_string(index)).substr(0,32);PrivateDirectory directory(parent.path()/journal);if(directory.Read("transaction-owner")!=options.cleanup_retry_request.filename().string()+'\n'+std::to_string(index)+'\n')return 2;if(maintenance){auto entries=directory.Entries();std::sort(entries.begin(),entries.end());if(entries!=std::vector<std::string>{"inventory","transaction-owner"})return 2;}expected.push_back(journal);}
          std::sort(expected.begin(),expected.end());if(names!=expected)return 2;
        }
      }
      if(helpers) {
        options.helper_fixture=std::make_shared<PrivateDirectory>(argv[4]);
        if(options.helper_fixture->Read("helper-fixture")!="StarryFish fixed helper fixture v1\n") return 2;
      }
      options.smoke = true;
      options.smoke_resume = phase!="fresh" && phase!="helpers" && phase!="login" && dual!=1;
      options.login_fixture=phase=="login";
      options.dual_fixture=dual;
      options.helpers_installed=helpers && phase!="helpers";
      options.helper_storage_resume=helpers && phase!="helpers" && phase!="helpers-installed";
      options.helper_failure_fixture=phase=="helpers-failed";
      options.helper_restored_fixture=phase=="helpers-restored";
      options.smoke_uncertain = phase=="uncertain";
      options.fixture_origin = "http://127.0.0.1:" + port;
      options.home = options.fixture_origin + "/home";
      if(helpers) options.home="https://game.granbluefantasy.jp/#arcarum3/synthetic";
      if(options.login_fixture)options.home="https://game.granbluefantasy.jp/#login";
#else
      if (argc != 1) return 2;
      NSArray<NSURL*>* paths = [[NSFileManager defaultManager] URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask];
      if (!paths.count) return 2;
      options.root = PrivateDirectory::CreateUnder(paths.firstObject.fileSystemRepresentation, "StarryFish");
      options.home = gbrowser::GbfHomeUrl();
#endif
      options.profiles = std::make_shared<ProfileStore>(options.root->path());
#ifdef STARRYFISH_SHELL_SMOKE
      if(!options.smoke_resume && !options.cleanup_fixture) options.root->CreateFile("shell-synthetic",synthetic_marker);
#endif
      options.browser_root = std::make_shared<PrivateDirectory>(options.profiles->OpenProfile(options.profiles->selected())->path() / "Browser");
      try { EnsureBundledExtensionIdentity(*options.profiles->OpenProfile(options.profiles->selected())); }
      catch (...) { std::cerr<<"StarryFish: extension identity is missing or unverified; legacy browser data retained; migration or recovery required\n"; throw; }
      const auto selected = options.profiles->OpenProfile(options.profiles->selected());
      options.settings_root = SettingsDirectory(options.root, selected);
      options.scripts.Load(selected);
      options.proxy_setup = PrepareProxySetup(options.profiles->OpenProfile(options.profiles->selected()), options.browser_root->Empty());
      options.resources = [[[NSBundle mainBundle] resourcePath] UTF8String];
    } catch (...) {
      std::cerr << "StarryFish: private application data could not be verified; existing files retained\n";
      return 2;
    }
    try {
      options.components=std::make_shared<ComponentStore>(options.root);
      options.components->ApplyPendingBeforeBrowserStart();
      options.helper_sources=options.components->CurrentPaths(&options.helper_assets, &options.tarou_tree);
#ifdef STARRYFISH_SHELL_SMOKE
      if(options.helper_fixture && !options.helpers_installed){
        options.helper_sources={options.helper_fixture->path()/"tarou",options.helper_fixture->path()/"arcarum-dungeon"};
        for(size_t i=0;i<2;++i){
          const auto package=InspectHelperArchive(ReadHelperArchive(options.helper_fixture->path()/(i==0?"tarou.zip":"arcarum-dungeon.zip")),i==0?HelperRole::Tarou:HelperRole::Arcarum);
          for(const auto& [name,bytes]:package.files)options.helper_assets[i].insert(name);
        }
      }
#endif
    } catch (...) {
      options.components.reset();options.helper_sources={};options.helper_assets={};options.tarou_tree.clear();
      std::cerr<<"StarryFish: helper component state could not be verified; existing files retained\n";
    }
    // Optional public cache failure must not prevent opening the browser.
    try {
#ifdef STARRYFISH_SHELL_SMOKE
      options.cache_root=PrivateDirectory::CreateUnder(options.cleanup_fixture?options.root->path().parent_path():options.root->path(),options.cleanup_fixture?"cache":"StaticCache");
#else
      NSArray<NSURL*>* caches=[[NSFileManager defaultManager] URLsForDirectory:NSCachesDirectory inDomains:NSUserDomainMask];
      if(caches.count) {
        auto parent=PrivateDirectory::CreateUnder(caches.firstObject.fileSystemRepresentation,"StarryFish");
        options.cache_root=PrivateDirectory::CreateUnder(parent->path(),"Static-v1");
      }
#endif
    } catch(...) {options.cache_root.reset();}
    CefScopedLibraryLoader library;
    if (!library.LoadInMain()) return 3;
    [StarryFishApplication sharedApplication];
    CefSettings settings;
    settings.command_line_args_disabled = true;
    settings.log_severity = LOGSEVERITY_DISABLE;
#ifdef STARRYFISH_SHELL_SMOKE
    settings.log_severity = LOGSEVERITY_ERROR;
    CefString(&settings.log_file) = ((options.cleanup_fixture?options.root->path().parent_path():options.root->path()) / "synthetic-cef.log").string();
#endif
    CefString(&settings.root_cache_path) = options.browser_root->path().string();
    CefString(&settings.cache_path) = (options.browser_root->path() / "Default").string();
    auto app = MakeShell(options);
    if (!CefInitialize(CefMainArgs(argc, argv), settings, app, nullptr)) return CefGetExitCode();
    CefRunMessageLoop();
    const bool restart = ShellRestartRequested();
    const bool cleanup = ShellCleanupRequested();
    const bool cancel_preparation = ShellCleanupCancellationRequested();
    const auto cleanup_remnant = ShellCleanupRemnant();
    const auto result = ShellExitCode();
    app = nullptr;
    CefShutdown();
#ifdef STARRYFISH_SHELL_SMOKE
    if(options.cleanup_fixture)std::cout<<"CLEANUP cef_shutdown=1"<<std::endl;
#endif
    try { options.root->Verify(); options.browser_root->Verify(); } catch (...) { return 2; }
    if(cleanup || IsCleanupRequest(cleanup_remnant)){
      try{
        if(!options.cache_root)throw StorageFailure();std::filesystem::path request;
        if(cleanup){options.profiles->CheckCleanup(*options.root);if(!options.components)throw StorageFailure();options.components->CheckCleanup(*options.root);request=PrepareCleanupRequest(*options.root,*options.cache_root);}
        else {PrepareCleanupRetry(cleanup_remnant,options.root->path(),options.cache_root->path());request=cleanup_remnant;
#ifdef STARRYFISH_SHELL_SMOKE
          if(options.cleanup_fixture>=7)std::cout<<"CLEANUP retry_wait_recorded="<<(PrivateDirectory(request).Read("wait.state")==std::to_string(getpid())+'\n')<<std::endl;
#endif
        }
#ifdef STARRYFISH_SHELL_SMOKE
        if(options.cleanup_fixture==6)PrivateDirectory(options.root->path().parent_path()).CreateFile("cleanup-interrupt","root0\n");
        if(options.cleanup_fixture==10)PrivateDirectory(options.root->path().parent_path()).CreateFile("cleanup-interrupt","prepared\n");
#endif
        const char* executable=[[[NSBundle mainBundle] executablePath] fileSystemRepresentation];auto path=request.string();
        char* arguments[]={const_cast<char*>(executable),const_cast<char*>(cancel_preparation?"--cancel-cleanup-child":"--cleanup-child"),path.data(),nullptr};pid_t child=0;
        if(posix_spawn(&child,executable,nullptr,nullptr,arguments,environ))throw StorageFailure();
#ifdef STARRYFISH_SHELL_SMOKE
        if(options.cleanup_fixture)std::cout<<"CLEANUP deferred=1"<<std::endl;
#endif
        return result;
      }catch(...){
        NSAlert* alert=[[[NSAlert alloc] init] autorelease];alert.messageText=@"未能启动应用数据清理";alert.informativeText=@"资料与缓存已保留。请检查目录权限和占用，再重新清理。";[alert addButtonWithTitle:@"好"];
#ifdef STARRYFISH_SHELL_SMOKE
        if(options.cleanup_fixture)dispatch_after(dispatch_time(DISPATCH_TIME_NOW,100*NSEC_PER_MSEC),dispatch_get_main_queue(),^{[alert.buttons.firstObject performClick:nil];});
#endif
        [alert runModal];return 2;
      }
    }
    if(!cleanup_remnant.empty()){
      const auto removed=cleanup_remnant.empty()?CleanupClosedData(options.root,*options.profiles,options.components.get(),options.cache_root):ResumeCleanup(cleanup_remnant);
#ifdef STARRYFISH_SHELL_SMOKE
      if(options.cleanup_fixture){std::cout<<"CLEANUP complete="<<removed.complete<<"\nCLEANUP started="<<removed.started<<std::endl;}
#endif
      NSAlert* alert=[[[NSAlert alloc] init] autorelease];
      alert.messageText=removed.complete?(cleanup_remnant.empty()?@"本应用数据已清理":@"所选清理残留已删除"):@"应用数据未能完整清理";
      if(!removed.complete){
        NSMutableString* detail=[NSMutableString stringWithString:removed.started?@"清理已开始，剩余内容保留在以下位置：":@"数据未通过安全检查，尚未删除。请检查目录权限、占用或未知文件："];
        if(removed.remaining.empty())[detail appendFormat:@"\n%s\n%s",options.root->path().c_str(),options.cache_root->path().c_str()];
        else for(const auto& path:removed.remaining)[detail appendFormat:@"\n%s",path.c_str()];
        alert.informativeText=detail;
      }
      [alert addButtonWithTitle:@"好"];
#ifdef STARRYFISH_SHELL_SMOKE
      if(options.cleanup_fixture)dispatch_after(dispatch_time(DISPATCH_TIME_NOW,100*NSEC_PER_MSEC),dispatch_get_main_queue(),^{[alert.buttons.firstObject performClick:nil];});
#endif
      [alert runModal];return removed.complete?0:2;
    }
    options = {};
    // No running CEF instance or profile catalogue lock during the exchange.
    if (auto request = TakeShellExport(); request && !result && restart) {
      bool exported = false;
      try { exported = RunExportReader(*request); } catch (...) {}
      if (!exported) {
        auto alert = [[[NSAlert alloc] init] autorelease];
        alert.messageText = @"加密导出未完成";
        alert.informativeText = @"请检查密码、文件位置和组件存储是否可用。原资料已保留，关闭提示后将重新打开浏览器。";
        [alert runModal];
      }
    }
    auto update = TakeShellUpdate();
    if (update && !result && !restart) {
      if (InstallAndReopen(update)) return 0;
      auto alert = [[[NSAlert alloc] init] autorelease];
      alert.messageText = @"无法完成更新或重新打开应用";
      alert.informativeText = @"请检查应用目录和旁边的 StarryFish Backup 文件夹。应用资料未被替换。";
      [alert runModal];
      return 4;
    }
    if (restart) {
      const char* executable = [[[NSBundle mainBundle] executablePath] fileSystemRepresentation];
      char* arguments[] = {const_cast<char*>(executable), nullptr}; pid_t child = 0;
      if (posix_spawn(&child, executable, nullptr, nullptr, arguments, environ)) return 4;
    }
    return result;
  }
}
