#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include "shell.h"
#include "profile_transfer.h"
#include "product_update.h"
#include "update_asset.h"
#include "bundled_extensions.h"
#include "proxy_controller.h"
#include "helper_document.h"
#include "login_client.h"
#include "download_prompt.h"
#include "login_resume_model.h"
#include "helper_download.h"
#include "browser_identity.h"
#include "helper_target_model.h"
#include "helper_window_model.h"
#include "tarou_pane.h"
#include "gbf_policy.h"
#include "icon_tab_model.h"
#include "game_navigation.h"
#include "browser_policy.h"
#include "bookmark_navigation_model.h"
#include "dual_pane_model.h"
#include "data_cleanup.h"
#include "embedded_scripts.h"
#include "cooldown_observer.h"
#include "capture_transport.h"
#include "skill_overlay.h"
#include "cache_cef.h"
#include "game_ui.h"
#include "game_input.h"
#include "model_view.h"
#include "page_actions.h"
#include <cmath>
#ifdef STARRYFISH_SHELL_SMOKE
#include "../checks/display_fixture.h"
#include "../checks/login_fixture.h"
#endif
#include "include/views/cef_display.h"
#include "include/base/cef_callback.h"
#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_download_handler.h"
#ifdef STARRYFISH_SHELL_SMOKE
#include "include/cef_dialog_handler.h"
#endif
#include "include/cef_color_ids.h"
#include "include/cef_image.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_fill_layout.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_browser_view_delegate.h"
#include "include/views/cef_button_delegate.h"
#include "include/views/cef_label_button.h"
#include "include/views/cef_overlay_controller.h"
#include "include/views/cef_textfield.h"
#include "include/views/cef_textfield_delegate.h"
#include "include/views/cef_window.h"
#include "include/views/cef_window_delegate.h"
#include "include/wrapper/cef_closure_task.h"
#include <CommonCrypto/CommonDigest.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <iostream>
#include <map>
#include <sstream>
#include <functional>
#include <thread>
#include <set>
namespace starryfish::mac { void DispatchShell(int command); }
@interface StarryFishMenuTarget : NSObject
- (void)command:(id)sender;
@end
@implementation StarryFishMenuTarget
- (void)command:(id)sender { starryfish::mac::DispatchShell(static_cast<int>([sender tag])); }
@end

enum ProfileAction : NSInteger { SwitchProfile, CreateProfile, RenameProfile, RecycleProfile };
enum ProfileItemState : NSInteger { AvailableProfile, CurrentProfile, RetiredProfile };

@interface StarryFishProfileForm : NSObject <NSTextFieldDelegate> {
 @public
  NSPopUpButton *profiles, *actions;
  NSTextField *name;
  NSButton *apply;
}
- (void)update:(id)sender;
@end
@implementation StarryFishProfileForm
- (void)update:(id)sender {
  const auto action = actions.indexOfSelectedItem;
  const auto state = profiles.selectedItem.tag;
  const BOOL needsName = action == CreateProfile || action == RenameProfile;
  profiles.enabled = action != CreateProfile;
  name.enabled = needsName;
  name.placeholderString = needsName ? @"输入新名称" : @"创建或重命名时填写";
  [actions itemAtIndex:RecycleProfile].title = state == RetiredProfile ? @"恢复资料" : @"移入回收站";
  [actions synchronizeTitleAndSelectedItem];
  apply.title = actions.titleOfSelectedItem;
  apply.enabled = (!needsName || name.stringValue.length > 0) &&
                  (action != SwitchProfile || state == AvailableProfile) &&
                  (action != RecycleProfile || state != CurrentProfile);
}
- (void)controlTextDidChange:(NSNotification*)notification { [self update:nil]; }
@end

namespace starryfish::mac {
using cef::GameUi;
using cef::LoginCallbacks;
using cef::LoginChannelProbe;
using cef::LoginClient;
namespace {
enum Command { Back=1, Forward, Reload, Address, NewTab, CloseTab, NextTab, PreviousTab,
  Quit, Profiles, ProxySettings, Theme, Layout, ZoomIn, ZoomOut, ZoomReset, Find, FindNext, FindPrevious, ProxyMenu, DualGame, CopyPrimary, HideLoading, SkillCooldown, CaptureInfo, CaptureStop, CaptureClear, CacheToggle, CacheInfo, CacheClear, HideMoba, HideSecondaryMenu, Downloads, InstallHelpers, TarouHelper, ArcarumHelper, DownloadHelpers, RestoreHelpers, CleanupData, ResumeDataCleanup, CancelDataCleanup, Releases, GameShortcuts, PageScripts, UpdateTarou, ReloadFresh, ExportSettings, ImportSettings, ModelControl, AutoPreview,
  DisconnectTarou };
constexpr char kDownloadsUrl[]="chrome://downloads/";
struct ChromeColors {
  cef_color_t toolbar, rail, field, ink, muted, accent, selected, hover, divider;
};
constexpr ChromeColors kLightChrome{
  0xfff7f9f9,0xffedf2f2,0xffffffff,0xff283f43,0xff64797b,0xff167d86,0xffcce7e5,0xffdfe8e8,0xffc7d4d4};
constexpr ChromeColors kDarkChrome{
  0xff1d292d,0xff172327,0xff263539,0xffdeebeb,0xffa4b9bb,0xff73d3d0,0xff254e51,0xff324449,0xff43565a};

struct ChromeTool { Command command; const char* label; NSString* symbol; const char* help; };
const ChromeTool kNavigationTools[] = {
  {Back,"后退",@"chevron.left","后退（⌘[）"}, {Forward,"前进",@"chevron.right","前进（⌘]）"},
  {Reload,"刷新",@"arrow.clockwise","刷新（⌘R）"}};
const ChromeTool kGameTools[] = {
  {TarouHelper,"太郎",@"scroll","显示／隐藏太郎助手"}, {ArcarumHelper,"肉鸽",@"map","显示／隐藏肉鸽助手"},
  {GameShortcuts,"键位",@"keyboard","游戏快捷键"},
  {DualGame,"双窗",@"rectangle.split.2x1","切换双游戏窗口"}, {CopyPrimary,"复制",@"arrow.left.to.line","主窗口网址复制到副窗口"},
  {Downloads,"下载",@"arrow.down.circle","下载管理"}, {Profiles,"资料",@"person.crop.circle","资料管理"},
  {ProxyMenu,"代理",@"network","代理情景模式"}, {Theme,"外观",@"circle.lefthalf.filled","切换浅色／深色"},
  {Layout,"布局",@"sidebar.right","切换工具栏布局"}};

NSColor* ChromeColor(cef_color_t color) {
  return [NSColor colorWithSRGBRed:((color>>16)&255)/255.0 green:((color>>8)&255)/255.0 blue:(color&255)/255.0 alpha:1];
}

// CEF Views consumes raster images. Draw the system symbol at each backing scale.
CefRefPtr<CefImage> ChromeSymbol(NSString* name,cef_color_t color) {
  NSImage* symbol=[NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
  if(!symbol || symbol.size.width<=0 || symbol.size.height<=0)return nullptr;
  auto image=CefImage::CreateImage();
  for(int scale:{1,2}) {
    const int size=16*scale;
    NSBitmapImageRep* bitmap=[[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:size pixelsHigh:size
        bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
        bytesPerRow:size*4 bitsPerPixel:32] autorelease];
    if(!bitmap)return nullptr;
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext=[NSGraphicsContext graphicsContextWithBitmapImageRep:bitmap];
    const double fit=size/std::max(symbol.size.width,symbol.size.height);
    const NSSize drawn=NSMakeSize(symbol.size.width*fit,symbol.size.height*fit);
    [symbol drawInRect:NSMakeRect((size-drawn.width)/2,(size-drawn.height)/2,drawn.width,drawn.height)
              fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1];
    [ChromeColor(color) setFill];
    NSRectFillUsingOperation(NSMakeRect(0,0,size,size),NSCompositingOperationSourceIn);
    [NSGraphicsContext restoreGraphicsState];
    NSData* png=[bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    if(!png || !image->AddPNG(scale,png.bytes,png.length))return nullptr;
  }
  return image;
}
std::string ExtensionOrigin(const std::string& path) {
  const auto leaf=std::filesystem::path(path).filename();
  if (leaf=="zeroomega") return std::string("chrome-extension://")+kZeroOmegaId;
  if (leaf=="Scripts") return std::string("chrome-extension://")+kScriptsId;
  unsigned char digest[CC_SHA256_DIGEST_LENGTH];CC_SHA256(path.data(),static_cast<CC_LONG>(path.size()),digest);
  std::string id;for(int i=0;i<16;++i) {id+='a'+(digest[i]>>4);id+='a'+(digest[i]&15);}
  return "chrome-extension://"+id;
}
bool DownloadsUrl(const std::string& url) {return url.size()<=8192 && url.substr(0,url.find_first_of("?#"))==kDownloadsUrl;}
using cef::PrepareDownloadPrompt;
class Shell;
bool ConfirmLeave(Shell*,bool,CefRefPtr<CefJSDialogCallback>);
Shell* active = nullptr;
bool restart_requested = false;
std::shared_ptr<PreparedUpdate> requested_update;
std::shared_ptr<ExportRequest> requested_export;
bool cleanup_requested = false;
bool cleanup_cancellation_requested = false;
std::filesystem::path cleanup_remnant_requested;
int exit_code = 0;
StarryFishMenuTarget* menu_target = nil;
void Alert(NSString* text) {
  NSAlert* alert = [[[NSAlert alloc] init] autorelease]; alert.messageText = text;
  [alert addButtonWithTitle:@"好"]; [alert runModal];
}
NSMenuItem* MenuItem(NSString* title, Command command, NSString* key = @"") {
  NSMenuItem* item = [[[NSMenuItem alloc] initWithTitle:title action:@selector(command:) keyEquivalent:key] autorelease];
  item.target = menu_target; item.tag = command; return item;
}
void InstallMenu(bool hide_loading,bool cache_enabled,bool hide_moba,bool hide_menu) {
  if (!menu_target) menu_target = [[StarryFishMenuTarget alloc] init];
  NSMenu* bar = [[[NSMenu alloc] initWithTitle:@"StarryFish"] autorelease];
  auto submenu = [&](NSString* title) {
    NSMenuItem* root = [[[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""] autorelease];
    NSMenu* menu = [[[NSMenu alloc] initWithTitle:title] autorelease]; root.submenu = menu; [bar addItem:root]; return menu;
  };
  NSMenu* app = submenu(@"StarryFish");
  [app addItemWithTitle:@"关于 StarryFish" action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
  [app addItem:MenuItem([NSString stringWithFormat:@"检查版本更新（当前 %s）…",
                         starryfish::browser::ProductVersion().c_str()], Releases)];
  [app addItem:MenuItem(@"启动时自动下载预览版更新", AutoPreview)];
  [app addItem:[NSMenuItem separatorItem]];
  [app addItem:MenuItem(@"清理本应用数据…",CleanupData)]; [app addItem:MenuItem(@"继续未完成的清理…",ResumeDataCleanup)]; [app addItem:MenuItem(@"撤销未开始的清理…",CancelDataCleanup)];
  [app addItem:[NSMenuItem separatorItem]]; [app addItem:MenuItem(@"退出 StarryFish", Quit, @"q")];
  NSMenu* file = submenu(@"文件"); [file addItem:MenuItem(@"新建标签", NewTab, @"t")];
  auto downloads=MenuItem(@"下载",Downloads,@"j");downloads.keyEquivalentModifierMask=NSEventModifierFlagCommand|NSEventModifierFlagShift;[file addItem:downloads];
  [file addItem:MenuItem(@"关闭标签", CloseTab, @"w")];
  [file addItem:[NSMenuItem separatorItem]]; [file addItem:MenuItem(@"资料管理…", Profiles)];
  [file addItem:MenuItem(@"加密导出当前资料…", ExportSettings)];
  [file addItem:MenuItem(@"导入为新资料…", ImportSettings)];
  [file addItem:[NSMenuItem separatorItem]];
  [file addItem:MenuItem(@"从本地 ZIP 安装助手…",InstallHelpers)];
  [file addItem:MenuItem(@"联网安装助手…",DownloadHelpers)];
  [file addItem:MenuItem(@"检查太郎更新…",UpdateTarou)];
  [file addItem:MenuItem(@"恢复上一次助手…",RestoreHelpers)];
  NSMenu* edit = submenu(@"编辑");
  for (NSArray* pair in @[@[@"撤销", @"undo:", @"z"], @[@"剪切", @"cut:", @"x"], @[@"复制", @"copy:", @"c"],
      @[@"粘贴", @"paste:", @"v"], @[@"全选", @"selectAll:", @"a"]]) {
    NSMenuItem* item = [[[NSMenuItem alloc] initWithTitle:pair[0] action:NSSelectorFromString(pair[1]) keyEquivalent:pair[2]] autorelease];
    [edit addItem:item];
  }
  [edit addItem:MenuItem(@"查找…", Find, @"f")]; [edit addItem:MenuItem(@"查找下一个", FindNext, @"g")];
  auto previous = MenuItem(@"查找上一个", FindPrevious, @"g");
  previous.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagShift;
  [edit addItem:previous];
  NSMenu* navigation = submenu(@"导航"); [navigation addItem:MenuItem(@"后退", Back, @"[")];
  [navigation addItem:MenuItem(@"前进", Forward, @"]")]; [navigation addItem:MenuItem(@"刷新", Reload, @"r")];
  auto fresh = MenuItem(@"强制刷新", ReloadFresh, @"r");
  fresh.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagShift;
  [navigation addItem:fresh];
  [navigation addItem:MenuItem(@"地址栏", Address, @"l")]; [navigation addItem:MenuItem(@"代理情景模式…", ProxyMenu)];
  NSMenu* view = submenu(@"显示"); [view addItem:MenuItem(@"切换双游戏窗口",DualGame)]; [view addItem:MenuItem(@"主窗口网址复制到副窗口",CopyPrimary)]; [view addItem:MenuItem(@"切换浅色／深色", Theme)];
  [view addItem:MenuItem(@"太郎助手",TarouHelper)]; [view addItem:MenuItem(@"肉鸽助手",ArcarumHelper)];
  [view addItem:MenuItem(@"切换工具栏布局", Layout)]; [view addItem:MenuItem(@"放大", ZoomIn, @"+")];
  [view addItem:MenuItem(@"缩小", ZoomOut, @"-")]; [view addItem:MenuItem(@"实际大小", ZoomReset, @"0")];
  NSMenuItem* features=[[[NSMenuItem alloc] initWithTitle:@"功能" action:nil keyEquivalent:@""] autorelease];
  features.submenu=[[[NSMenu alloc] initWithTitle:@"功能"] autorelease];[view addItem:features];
  auto loading=MenuItem(@"隐藏 GBF 加载小人和文字",HideLoading);loading.state=hide_loading?NSControlStateValueOn:NSControlStateValueOff;
  [features.submenu addItem:loading];
  auto moba=MenuItem(@"隐藏 Moba 左栏",HideMoba);moba.state=hide_moba?NSControlStateValueOn:NSControlStateValueOff;[features.submenu addItem:moba];
  auto menu=MenuItem(@"隐藏副窗菜单",HideSecondaryMenu);menu.state=hide_menu?NSControlStateValueOn:NSControlStateValueOff;[features.submenu addItem:menu];
  [features.submenu addItem:MenuItem(@"技能 CD 悬浮条",SkillCooldown)];
  auto disconnect = MenuItem(@"断开太郎调试连接", DisconnectTarou);
  disconnect.hidden = YES;
  [features.submenu addItem:disconnect];
  [features.submenu addItem:MenuItem(@"游戏快捷键…",GameShortcuts)];
  [features.submenu addItem:MenuItem(@"允许模型后台操作主游戏窗",ModelControl)];
  [features.submenu addItem:MenuItem(@"书签与汉化…",PageScripts)];
  [features.submenu addItem:MenuItem(@"网络抓取（MCP）…",CaptureInfo)];
  [features.submenu addItem:MenuItem(@"停止网络抓取",CaptureStop)];
  [features.submenu addItem:MenuItem(@"清空抓取记录",CaptureClear)];
  auto cache=MenuItem(@"缓存公开 GBF 静态资源",CacheToggle);cache.state=cache_enabled?NSControlStateValueOn:NSControlStateValueOff;
  [features.submenu addItem:cache];
  [features.submenu addItem:MenuItem(@"静态缓存信息…",CacheInfo)];
  [features.submenu addItem:MenuItem(@"清空静态缓存",CacheClear)];
  [NSApp setMainMenu:bar];
}
NSMenuItem* FeatureMenuItem(int command) {
  NSMenu* features=[[[[[NSApp mainMenu] itemWithTitle:@"显示"] submenu] itemWithTitle:@"功能"] submenu];
  return [features itemWithTag:command];
}
class BrowserDelegate : public CefBrowserViewDelegate {
 public:
  explicit BrowserDelegate(Shell* owner):owner_(owner){}
  bool OnPopupBrowserViewCreated(CefRefPtr<CefBrowserView>,CefRefPtr<CefBrowserView> popup,bool devtools) override;
  cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; }
 private: Shell* owner_;IMPLEMENT_REFCOUNTING(BrowserDelegate);
};
#ifdef STARRYFISH_SHELL_SMOKE
class FixtureEvaluation : public CefDevToolsMessageObserver {
 public:
  void Send(CefRefPtr<CefBrowser> browser,const std::string& expression) {
    browser_=browser;url_=browser->GetMainFrame()->GetURL();frame_=browser->GetMainFrame()->GetIdentifier();
    registration_=browser->GetHost()->AddDevToolsMessageObserver(this);
    auto p=CefDictionaryValue::Create();p->SetString("expression",expression);p->SetBool("awaitPromise",true);p->SetBool("returnByValue",true);
    pending_=browser->GetHost()->ExecuteDevToolsMethod(0,"Runtime.evaluate",p);if(!pending_) Stop();
  }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser,int id,bool success,const void* data,size_t size) override {
    if(!pending_ || id!=pending_) return;
    if(success && browser_ && browser_->IsSame(browser) && browser->GetMainFrame()->GetURL()==url_ &&
        browser->GetMainFrame()->GetIdentifier()==frame_ && data && size<=4096) {
      auto v=CefParseJSON(CefString(static_cast<const char*>(data),size),JSON_PARSER_RFC);
      auto response=v && v->GetType()==VTYPE_DICTIONARY?v->GetDictionary():nullptr;
      auto result=response?response->GetDictionary("result"):nullptr;
      success_=response && !response->HasKey("exceptionDetails") && result && result->GetType("value")==VTYPE_BOOL && result->GetBool("value");
    }
    Stop();
  }
  void Stop(){pending_=0;complete_=true;registration_=nullptr;browser_=nullptr;}
  bool complete() const{return complete_;}
  bool success() const{return success_;}
 private:
  CefRefPtr<CefBrowser> browser_;CefRefPtr<CefRegistration> registration_;
  std::string url_,frame_;int pending_=0;bool complete_=false,success_=false;
  IMPLEMENT_REFCOUNTING(FixtureEvaluation);
};
class FixtureInput : public CefDevToolsMessageObserver {
 public:
  void Send(CefRefPtr<CefBrowser> browser,const std::string& button="middle",int x=140,int y=120) {
    registration_=browser->GetHost()->AddDevToolsMessageObserver(this);
    for(const auto* type:{"mousePressed","mouseReleased"}) {
      auto p=CefDictionaryValue::Create();p->SetString("type",type);p->SetString("button",button);
      p->SetInt("buttons",std::string(type)=="mousePressed"?(button=="middle"?4:1):0);p->SetInt("x",x);p->SetInt("y",y);p->SetInt("clickCount",1);
      const int id=browser->GetHost()->ExecuteDevToolsMethod(0,"Input.dispatchMouseEvent",p);
      if(id) pending_.insert(id);else success_=false;
    }
  }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>,int id,bool success,const void*,size_t) override {
    if(!pending_.erase(id)) return;success_=success_ && success;
    if(pending_.empty()) registration_=nullptr;
  }
  bool complete() const {return pending_.empty();}
  bool success() const {return success_;}
  void Stop() {registration_=nullptr;}
 private:
  std::set<int> pending_;CefRefPtr<CefRegistration> registration_;bool success_=true;
  IMPLEMENT_REFCOUNTING(FixtureInput);
};
#endif
class ImageCallback : public CefDownloadImageCallback {
 public:
  explicit ImageCallback(std::function<void(CefRefPtr<CefImage>)> done):done_(std::move(done)){}
  void OnDownloadImageFinished(const CefString&,int status,CefRefPtr<CefImage> image) override {
    done_((status>=200 && status<300) || status==304 ? image : nullptr);
  }
 private:
  std::function<void(CefRefPtr<CefImage>)> done_;
  IMPLEMENT_REFCOUNTING(ImageCallback);
};
// CEF Chrome style permits one BrowserView per Window. Each tab owns a
// frameless child Window; the parent supplies the common application chrome.
class TabWindow : public CefWindowDelegate {
 public:
  TabWindow(Shell* owner, int id, CefRefPtr<CefBrowserView> view) : owner_(owner), id_(id), view_(view) {}
  void OnWindowCreated(CefRefPtr<CefWindow>) override;
  void OnWindowDestroyed(CefRefPtr<CefWindow>) override;
  CefRefPtr<CefWindow> GetParentWindow(CefRefPtr<CefWindow>, bool* menu, bool*) override;
  bool IsFrameless(CefRefPtr<CefWindow>) override { return true; }
  bool CanResize(CefRefPtr<CefWindow>) override;
  void OnWindowBoundsChanged(CefRefPtr<CefWindow>,const CefRect&) override;
  void OnWindowActivationChanged(CefRefPtr<CefWindow>, bool active) override;
  bool CanClose(CefRefPtr<CefWindow>) override {
    auto browser=view_?view_->GetBrowser():nullptr;
#ifdef STARRYFISH_SHELL_SMOKE
    std::cout<<"SHELL diagnostic_child_close="<<id_<<","<<(browser?browser->GetIdentifier():-1)<<std::endl;
#endif
    return !browser || browser->GetHost()->TryCloseBrowser();
  }
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; }
 private:
  Shell* owner_; int id_; CefRefPtr<CefBrowserView> view_;
  IMPLEMENT_REFCOUNTING(TabWindow);
};
class PageClient : public CefClient, public CefLifeSpanHandler, public CefDisplayHandler,
    public CefLoadHandler, public CefRequestHandler,
    public CefKeyboardHandler, public CefJSDialogHandler, public CefDownloadHandler
#ifdef STARRYFISH_SHELL_SMOKE
    ,public CefDialogHandler
#endif
    {
 public:
  PageClient(Shell* owner, int tab, bool popup = false);
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override { return this; }
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override {return this;}
  bool OnBeforeDownload(CefRefPtr<CefBrowser>,CefRefPtr<CefDownloadItem>,const CefString&,CefRefPtr<CefBeforeDownloadCallback>) override;
  bool OnOpenURLFromTab(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,const CefString&,WindowOpenDisposition,bool) override;
  void OnAfterCreated(CefRefPtr<CefBrowser>) override;
  void OnBeforeClose(CefRefPtr<CefBrowser>) override;
  void OnAddressChange(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString&) override;
  void OnTitleChange(CefRefPtr<CefBrowser>, const CefString&) override;
  void OnFaviconURLChange(CefRefPtr<CefBrowser>, const std::vector<CefString>&) override;
  void OnLoadingStateChange(CefRefPtr<CefBrowser>, bool, bool, bool) override;
  void OnLoadStart(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,TransitionType) override;
  void OnLoadEnd(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,int) override;
  void OnLoadError(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,ErrorCode,const CefString&,const CefString&) override;
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser>,TerminationStatus,int,const CefString&) override;
  bool OnBeforeBrowse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest>, bool, bool) override;
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
      CefRefPtr<CefRequest>, bool, bool, const CefString&, bool& disable) override;
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString&, const CefString&, WindowOpenDisposition,
      bool, const CefPopupFeatures&, CefWindowInfo&, CefRefPtr<CefClient>&, CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override;
  void OnBeforePopupAborted(CefRefPtr<CefBrowser>,int popup_id) override;
  bool OnPreKeyEvent(CefRefPtr<CefBrowser>, const CefKeyEvent&, CefEventHandle, bool*) override;
  bool OnBeforeUnloadDialog(CefRefPtr<CefBrowser>, const CefString&, bool, CefRefPtr<CefJSDialogCallback>) override;
#ifdef STARRYFISH_SHELL_SMOKE
  CefRefPtr<CefDialogHandler> GetDialogHandler() override {return this;}
  bool OnFileDialog(CefRefPtr<CefBrowser>,FileDialogMode,const CefString&,const CefString&,const std::vector<CefString>&,const std::vector<CefString>&,const std::vector<CefString>&,CefRefPtr<CefFileDialogCallback>) override;
  void OnDownloadUpdated(CefRefPtr<CefBrowser>,CefRefPtr<CefDownloadItem>,CefRefPtr<CefDownloadItemCallback>) override;
  bool OnConsoleMessage(CefRefPtr<CefBrowser>,cef_log_severity_t,const CefString&,const CefString&,int) override;
#endif
 private:
  Shell* owner_;
  int tab_;
  bool popup_,downloads_;
  std::function<bool(const std::string&)> resource_allowed_;
  std::shared_ptr<cache::Service> cache_;
  std::shared_ptr<cache::View> cache_view_;
#ifdef STARRYFISH_SHELL_SMOKE
  bool login_fixture_=false;
#endif
  IMPLEMENT_REFCOUNTING(PageClient);
};
struct AuxiliaryAccess {
  std::atomic<bool> allowed{false};
  std::string origin,page;
  std::shared_ptr<const std::set<std::string>> assets;
  bool Resource(const std::string& url)const{
    if(!allowed.load() || url.size()>4096)return false;
    if(url.rfind("blob:"+origin+"/",0)==0)return true;
    if(url.rfind(origin+'/',0)!=0 || !assets)return false;
    const auto path=url.substr(origin.size()+1,url.find_first_of("?#",origin.size()+1)-origin.size()-1);
    return assets->count(path)!=0;
  }
};
class AuxiliaryClient : public CefClient,public CefLifeSpanHandler,public CefRequestHandler,
    public CefLoadHandler,public CefDisplayHandler,public CefDownloadHandler,public CefJSDialogHandler
#ifdef STARRYFISH_SHELL_SMOKE
    ,public CefDialogHandler
#endif
    {
 public:
  explicit AuxiliaryClient(Shell* owner):owner_(owner),access_(std::make_shared<AuxiliaryAccess>()){}
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler()override{return this;}
  CefRefPtr<CefRequestHandler> GetRequestHandler()override{return this;}
  CefRefPtr<CefLoadHandler> GetLoadHandler()override{return this;}
  CefRefPtr<CefDisplayHandler> GetDisplayHandler()override{return this;}
  CefRefPtr<CefDownloadHandler> GetDownloadHandler()override{return this;}
  CefRefPtr<CefJSDialogHandler> GetJSDialogHandler()override{return this;}
  void OnAfterCreated(CefRefPtr<CefBrowser>)override;
  void OnBeforeClose(CefRefPtr<CefBrowser>)override;
  bool OnBeforeBrowse(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,CefRefPtr<CefRequest>,bool,bool)override;
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,CefRefPtr<CefRequest>,bool,bool,const CefString&,bool&)override;
  bool OnBeforePopup(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,int,const CefString&,const CefString&,WindowOpenDisposition,bool,const CefPopupFeatures&,CefWindowInfo&,CefRefPtr<CefClient>&,CefBrowserSettings&,CefRefPtr<CefDictionaryValue>&,bool*)override{return true;}
  bool OnConsoleMessage(CefRefPtr<CefBrowser>,cef_log_severity_t,const CefString&,const CefString&,int)override;
  void OnLoadEnd(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,int)override;
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser>,TerminationStatus,int,const CefString&)override;
  bool OnBeforeDownload(CefRefPtr<CefBrowser>,CefRefPtr<CefDownloadItem>,const CefString&,CefRefPtr<CefBeforeDownloadCallback>)override;
  bool OnBeforeUnloadDialog(CefRefPtr<CefBrowser>,const CefString&,bool,CefRefPtr<CefJSDialogCallback>)override;
#ifdef STARRYFISH_SHELL_SMOKE
  CefRefPtr<CefDialogHandler> GetDialogHandler()override{return this;}
  bool OnFileDialog(CefRefPtr<CefBrowser>,FileDialogMode,const CefString&,const CefString&,const std::vector<CefString>&,const std::vector<CefString>&,const std::vector<CefString>&,CefRefPtr<CefFileDialogCallback>)override;
  void OnDownloadUpdated(CefRefPtr<CefBrowser>,CefRefPtr<CefDownloadItem>,CefRefPtr<CefDownloadItemCallback>)override;
#endif
 private:
  Shell* owner_;
  std::shared_ptr<AuxiliaryAccess> access_;
  IMPLEMENT_REFCOUNTING(AuxiliaryClient);
};

class Shell : public CefWindowDelegate, public CefButtonDelegate, public CefTextfieldDelegate {
 public:
  explicit Shell(ShellOptions options) : options_(std::move(options)), settings_(options_.settings_root, "window.state"), pane_settings_(options_.settings_root,"panes.state"), display_settings_(options_.settings_root,"display.state"), cache_settings_(options_.settings_root,"cache.state"), crop_settings_(options_.settings_root,"crop.state"), helper_settings_(options_.settings_root,"helpers.state") {
    try {
      key_settings_ = std::make_unique<AtomicState>(options_.settings_root, "game-keys.state");
      if (key_settings_->bytes()) bindings_ = gbrowser::characters::Decode(*key_settings_->bytes());
    } catch (...) {
      key_settings_.reset();
      bindings_ = gbrowser::characters::Defaults();
    }
    try {
      skill_settings_ = std::make_unique<AtomicState>(options_.settings_root, "skill-overlay.state");
      if (skill_settings_->bytes())
        skill_enabled_ = starryfish::browser::DecodeSkillOverlay(*skill_settings_->bytes()).value();
    } catch (...) {
      skill_settings_.reset();
      skill_enabled_ = false;
    }
    if(helper_settings_.bytes()) {
      std::istringstream in(*helper_settings_.bytes());std::string version;if(!(in>>version) || version!="SF-MAC-HELPERS-1")throw StorageFailure();
      for(auto& pane:helpers_){int visible,floating;if(!(in>>visible>>floating>>pane.width) || (visible!=0 && visible!=1) || (floating!=0 && floating!=1) || pane.width<240 || pane.width>1000)throw StorageFailure();pane.visible=visible;pane.floating=floating;}
      if(!(in>>std::ws).eof())throw StorageFailure();
    }
    if(crop_settings_.bytes()) {
      std::istringstream in(*crop_settings_.bytes());std::string version;int moba,menu;
      if(!(in>>version>>moba>>menu) || (version!="SF-MAC-CROP-1" && version!="SF-MAC-CROP-2") || (moba!=0 && moba!=1) || (menu!=0 && menu!=1)) throw StorageFailure();
      if(version=="SF-MAC-CROP-2" && (!(in>>secondary_menu_width_) || secondary_menu_width_<0 || secondary_menu_width_>8192)) throw StorageFailure();
      if(!(in>>std::ws).eof()) throw StorageFailure();
      hide_moba_=moba;hide_secondary_menu_=menu;
    }
    if (settings_.bytes()) {
      std::istringstream in(*settings_.bytes()); std::string version; int dark, layout;
      if (!(in >> version >> width_ >> height_ >> dark >> layout) || version != "SF-MAC-WINDOW-1" ||
          width_ < 640 || width_ > 10000 || height_ < 480 || height_ > 10000 || (dark != 0 && dark != 1) || (layout != 0 && layout != 1) || !(in >> std::ws).eof()) throw StorageFailure();
      dark_ = dark; alternate_ = layout;
    }
    if(pane_settings_.bytes()) {
      std::istringstream in(*pane_settings_.bytes());std::string version;int dual;
      if(!(in>>version>>dual>>game_width_) || version!="SF-MAC-PANES-1" || (dual!=0 && dual!=1) ||
          game_width_<0 || game_width_>10000 || !(in>>std::ws).eof()) throw StorageFailure();
      dual_=dual;secondary_pending_=dual_;
    }
    if(display_settings_.bytes()) {
      const auto& bytes=*display_settings_.bytes();
      if(bytes!="SF-MAC-DISPLAY-1\n0\n" && bytes!="SF-MAC-DISPLAY-1\n1\n") throw StorageFailure();
      hide_loading_=bytes=="SF-MAC-DISPLAY-1\n1\n";
    }
    if(cache_settings_.bytes()) {
      if(*cache_settings_.bytes()!="STARRYFISH-CACHE-ON\n" && *cache_settings_.bytes()!="STARRYFISH-CACHE-OFF\n") throw StorageFailure();
      cache_enabled_=*cache_settings_.bytes()=="STARRYFISH-CACHE-ON\n";
    }
    try {if(options_.cache_root) {cache_=cache::Service::Create(options_.cache_root);cache_->Enable(cache_enabled_);}} catch(...) {cache_.reset();}
    proxy_url_ = ExtensionOrigin(options_.resources+"/zeroomega")+"/options.html";
    for(size_t i=0;i<2;++i)if(!options_.helper_sources[i].empty()){
      helper_origins_[i]=ExtensionOrigin(options_.helper_sources[i].string());
      helper_assets_[i]=std::make_shared<const std::set<std::string>>(options_.helper_assets[i]);
    }
    active = this;
    try {capture_server_=std::make_unique<CaptureServer>([this](const std::string& request){return CaptureCommand(capture_,request);});}
    catch(...) {capture_server_=nullptr;}
  }
  ~Shell() override {
    if (model_) model_->Stop();
    capture_server_.reset();
    if(login_probe_)login_probe_->Cancel();if(login_client_)login_client_->Invalidate();
#ifdef STARRYFISH_SHELL_SMOKE
    if(smoke_input_) smoke_input_->Stop();
    if(helper_evaluation_) helper_evaluation_->Stop();
#endif
    if(target_document_)target_document_->Detach();
    if(zoom_document_)zoom_document_->Detach();
    for(auto& pane:helpers_){if(pane.document)pane.document->Detach();if(pane.identity_query)pane.identity_query->Cancel();}
    for(auto& [id,window]:auxiliary_windows_){window.access->allowed=false;if(window.query)window.query->Cancel();}
    for(auto& [id,tab]:tabs_) if(tab.cooldown) tab.cooldown->Detach();
    capture_.Clear();if(active==this) active=nullptr;
  }
  struct Tab { int id; bool fixed, closing = false, controller = false; std::string url, title; CefRefPtr<CefBrowserView> view; CefRefPtr<CefBrowser> browser; CefRefPtr<CefLabelButton> button; CefRefPtr<CefWindow> window; bool closed=false; uint64_t icon_epoch=0; std::string icon_url; bool icon_pending=false, has_icon=false; CefRefPtr<CefOverlayController> overlay; bool secondary=false; uint64_t completed_loads=0; CefRefPtr<CooldownObserver> cooldown; std::string battle_route; CefRefPtr<GameUi> game_ui; int moba_pixels=0; bool downloads=false; std::shared_ptr<cache::View> cache_view=std::make_shared<cache::View>(); int helper=-1; uint64_t navigation_epoch=0; double zoom_desired=0; bool zoom_pending=false,zoom_ready=false; };
  bool ZoomSurface(const Tab& tab) const {
    return !tab.controller && !tab.downloads && tab.helper<0 && tab.browser && !tab.closing && gbrowser::IsBrowserNetworkUrl(tab.browser->GetMainFrame()->GetURL());
  }
  void ConfigureViewZoom() {
    if(closing_ || !zoom_document_ || zoom_document_->busy() || !proxy_ || !proxy_->ready() || proxy_->busy())return;
    struct View {int id;uint64_t epoch;std::string frame,url;};std::vector<View> pending;
    for(const auto& [id,tab]:tabs_)if(tab.zoom_pending && ZoomSurface(tab) && !tab.browser->IsLoading() && tab.completed_loads)
      pending.push_back({id,tab.navigation_epoch,tab.browser->GetMainFrame()->GetIdentifier(),tab.browser->GetMainFrame()->GetURL()});
    if(pending.empty())return;
    // Match WebView2's per-view scope before applying the native zoom value.
    const auto body=R"sf(
      const tabs=await chrome.tabs.query({});
      if(!Array.isArray(tabs) || tabs.length>32)return 'unknown';
      for(const tab of tabs){
        if(!Number.isInteger(tab?.id) || tab.id<=0 || tab.id>2147483647 || typeof tab.url!=='string')continue;
        let url;try{url=new URL(tab.url);}catch(_){continue;}
        if(!['http:','https:'].includes(url.protocol))continue;
        const before=await chrome.tabs.getZoomSettings(tab.id);
        if(before?.mode!=='automatic')return 'unknown';
        if(before.scope==='per-tab')continue;
        if(before.scope!=='per-origin')return 'unknown';
        if(this!==document || location.href.split('#')[0]!==EXPECTED)return 'unknown';
        await chrome.tabs.setZoomSettings(tab.id,{mode:'automatic',scope:'per-tab'});
        const after=await chrome.tabs.getZoomSettings(tab.id);
        if(after?.mode!=='automatic' || after.scope!=='per-tab')return 'unknown';
      }
      return 'ready';
    )sf";
    auto value=CefValue::Create();value->SetString(proxy_url_);auto script=std::string(body);
    script.replace(script.find("EXPECTED"),8,CefWriteJSON(value,JSON_WRITER_DEFAULT).ToString());
    zoom_document_->Call(script,[this,pending](bool success,const std::string& reply){
      for(const auto& view:pending){const auto found=tabs_.find(view.id);if(found==tabs_.end())continue;auto& tab=found->second;
        if(closing_ || !ZoomSurface(tab) || tab.navigation_epoch!=view.epoch || tab.browser->GetMainFrame()->GetIdentifier()!=view.frame || tab.browser->GetMainFrame()->GetURL()!=view.url)continue;
        tab.zoom_pending=false;tab.zoom_ready=success && reply=="ready";
        if(tab.zoom_ready)tab.browser->GetHost()->SetZoomLevel(tab.zoom_desired);
      }
    });
  }
  void ZoomView(CefRefPtr<CefBrowser> browser,int command) {
    if(!browser)return;
    for(auto& [id,tab]:tabs_)if(tab.browser==browser && ZoomSurface(tab)){
      const double current=tab.zoom_ready?browser->GetHost()->GetZoomLevel():tab.zoom_desired;
      tab.zoom_desired=command==ZoomReset?0:std::clamp(current+(command==ZoomIn?0.5:-0.5),-5.0,5.0);
      if(tab.zoom_ready)browser->GetHost()->SetZoomLevel(tab.zoom_desired);
      else{tab.zoom_pending=true;ConfigureViewZoom();}
      return;
    }
    const double current=browser->GetHost()->GetZoomLevel();
    browser->GetHost()->SetZoomLevel(command==ZoomReset?0:std::clamp(current+(command==ZoomIn?0.5:-0.5),-5.0,5.0));
  }
  struct HelperPane {
    int id=0,target=0,width=400;
    bool visible=false,floating=true,ready=false,failed=false,retry=false,disconnected=false;
    CefRefPtr<HelperDocument> document;
    CefRefPtr<BrowserIdentityQuery> identity_query;
    std::optional<BrowserIdentity> identity;
    uint64_t identity_epoch=0;
    std::string identity_native_frame;
    CefRefPtr<CefLabelButton> status;
    CefRefPtr<CefPanel> header;
  };
  static NSWindow* NativeWindow(CefRefPtr<CefWindow> window) {
    if(!window)return nil;id handle=(__bridge id)window->GetWindowHandle();
    return [handle isKindOfClass:[NSWindow class]]?handle:([handle isKindOfClass:[NSView class]]?[handle window]:nil);
  }
  int HelperIndex(int id) const {const auto found=tabs_.find(id);return found==tabs_.end()?-1:found->second.helper;}
  bool IsHelper(int id) const {return HelperIndex(id)>=0;}
  bool AllowedForTab(int id,const std::string& url,bool popup,bool downloads) const {
    const auto found=tabs_.find(id);
    if(!popup && found!=tabs_.end() && found->second.helper>=0) {
      const auto& pane=helpers_[found->second.helper];
      const auto expected=helper_origins_[found->second.helper]+(found->second.helper==0?"/src/views/sidePanel/main.html?"+std::to_string(pane.target):"/src/panel/index.html");
      return pane.id==id && url.substr(0,url.find('#'))==expected;
    }
    return Allowed(url,!popup && IsController(id),popup,downloads);
  }
  bool HelperGameCurrent() const {
    const auto found=tabs_.find(1);return !closing_ && found!=tabs_.end() && !found->second.closing && found->second.browser &&
        gbrowser::IsTarouGamePage(found->second.browser->GetMainFrame()->GetURL());
  }
  int DockedHelperWidth() const {
    int width=0;for(const auto& pane:helpers_)if(pane.visible && !pane.floating && pane.id)width+=pane.width+6;return width;
  }
  CefRect HelperBounds(int index) const {
    auto area=contents_->GetBoundsInScreen();int right=area.x+area.width;
    for(int i=1;i>index;--i)if(helpers_[i].visible && !helpers_[i].floating && helpers_[i].id)right-=helpers_[i].width+6;
    return {right-helpers_[index].width,area.y,helpers_[index].width,area.height};
  }
  bool ResizeHelpers(int before) {
    if(!window_)return false;const int change=DockedHelperWidth()-before;if(!change)return true;
    if(window_->IsMaximized() || window_->IsFullscreen())return change<0;
    auto bounds=window_->GetBoundsInScreen();const auto work=window_->GetDisplay()->GetWorkArea();
    const int width=std::max(640,bounds.width+change);
    if(width>bounds.width && (bounds.x+width>work.x+work.width || bounds.x<work.x))return false;
    bounds.width=width;window_->SetBounds(bounds);return true;
  }
  struct AuxiliaryWindow {
    CefRefPtr<CefBrowser> browser;
    CefRefPtr<BrowserIdentityQuery> query;
    std::shared_ptr<AuxiliaryAccess> access;
    int source=-1,entry_role=-1;
    std::string page;
    bool begun=false,blocked_initial=false,focused=false,loaded=false;
  };
  std::string HelperPage(int index)const{
    return helper_origins_[index]+(index==0?"/src/views/sidePanel/main.html?"+std::to_string(helpers_[index].target):"/src/panel/index.html");
  }
  bool WindowSource(int index)const{
    const auto& pane=helpers_[index];const auto tab=tabs_.find(pane.id);
    if(closing_ || !target_valid_ || !HelperGameCurrent() || !pane.ready || pane.failed || !pane.identity || tab==tabs_.end() || tab->second.closing || !tab->second.browser)return false;
    const auto frame=tab->second.browser->GetMainFrame();
    return frame && tab->second.navigation_epoch==pane.identity_epoch && frame->GetIdentifier()==pane.identity_native_frame &&
        gbrowser::helper::WindowPage(HelperPage(index),frame->GetURL());
  }
  static NSWindow* AuxiliaryNativeWindow(CefRefPtr<CefBrowser> browser){
    id handle=(__bridge id)browser->GetHost()->GetWindowHandle();
    return [handle isKindOfClass:[NSWindow class]]?handle:([handle isKindOfClass:[NSView class]]?[handle window]:nil);
  }
  void HideAuxiliary(int browser_id){
    const auto found=auxiliary_windows_.find(browser_id);if(found==auxiliary_windows_.end() || found->second.access->allowed)return;
    auto native=AuxiliaryNativeWindow(found->second.browser);
    if(native){found->second.focused|=native.isKeyWindow;[native orderOut:nil];}
  }
  void BeginAuxiliary(CefRefPtr<CefBrowser> browser,std::shared_ptr<AuxiliaryAccess> access){
    const int id=browser->GetIdentifier();popups_[id]=browser;
#ifdef STARRYFISH_SHELL_SMOKE
    ++helper_aux_created_;
#endif
    if(closing_ || auxiliary_windows_.size()>=gbrowser::helper::kWindowLimit || (!WindowSource(0) && !WindowSource(1)) ||
        !browser->GetHost()->GetRequestContext()->IsSharingWith(CefRequestContext::GetGlobalContext())){browser->GetHost()->CloseBrowser(true);return;}
    AuxiliaryWindow window;window.browser=browser;window.access=std::move(access);auxiliary_windows_.emplace(id,std::move(window));HideAuxiliary(id);
    CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,int id){self->HideAuxiliary(id);},CefRefPtr<Shell>(this),id));
    auxiliary_windows_.at(id).query=BrowserIdentityQuery::Start(browser,[self=CefRefPtr<Shell>(this),id](std::optional<BrowserIdentity> identity){
      const auto found=self->auxiliary_windows_.find(id);if(found==self->auxiliary_windows_.end())return;
      auto& window=found->second;window.query=nullptr;int source=-1;
      if(identity)for(int i=0;i<2;++i)if(self->WindowSource(i) && self->helpers_[i].identity->target==identity->opener && self->helpers_[i].identity->frame==identity->opener_frame)source=i;
      if(source<0 || (window.entry_role>=0 && window.entry_role!=source)){window.browser->GetHost()->CloseBrowser(true);return;}
      window.source=source;self->StartAuxiliary(id);
    });
    CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,int id){
      const auto found=self->auxiliary_windows_.find(id);if(found!=self->auxiliary_windows_.end() && !found->second.begun)found->second.browser->GetHost()->CloseBrowser(true);
    },CefRefPtr<Shell>(this),id),6000);
  }
  bool AuxiliaryNavigation(CefRefPtr<CefBrowser> browser,CefRefPtr<CefFrame> frame,const std::string& url){
    const auto found=auxiliary_windows_.find(browser->GetIdentifier());if(found==auxiliary_windows_.end() || closing_)return true;
    auto& window=found->second;
    if(url=="about:blank" && !window.begun && window.page.empty())return false;
    if(!frame->IsMain())return true;
    if(window.page.empty()){
      for(int i=0;i<2;++i){
        const auto entry=gbrowser::helper::WindowEntry(i==0?gbrowser::helper::WindowRole::Tarou:gbrowser::helper::WindowRole::Arcarum,helper_origins_[i],url);
        if(entry && helper_assets_[i] && helper_assets_[i]->count(entry->substr(0,entry->find('?')))){window.page=url;window.entry_role=i;break;}
      }
      if(window.page.empty() || (window.source>=0 && window.source!=window.entry_role)){browser->GetHost()->CloseBrowser(true);return true;}
    }
    if(!gbrowser::helper::WindowPage(window.page,url))return true;
    if(window.source<0){window.blocked_initial=true;return true;}
    if(!WindowSource(window.source)){browser->GetHost()->CloseBrowser(true);return true;}
    if(!window.access->allowed){
      window.access->origin=helper_origins_[window.source];window.access->page=window.page;window.access->assets=helper_assets_[window.source];window.access->allowed=true;
    }
    window.begun=true;ShowAuxiliary(window);return false;
  }
  void ShowAuxiliary(AuxiliaryWindow& window){
    auto native=AuxiliaryNativeWindow(window.browser);
    if(native){if(window.focused)[native makeKeyAndOrderFront:nil];else[native orderFront:nil];}
  }
  void StartAuxiliary(int id){
    const auto found=auxiliary_windows_.find(id);if(found==auxiliary_windows_.end())return;auto& window=found->second;
    if(window.source<0 || window.page.empty() || window.begun)return;
    if(window.source!=window.entry_role || !WindowSource(window.source)){window.browser->GetHost()->CloseBrowser(true);return;}
    window.access->origin=helper_origins_[window.source];window.access->page=window.page;window.access->assets=helper_assets_[window.source];window.access->allowed=true;
    window.begun=true;ShowAuxiliary(window);
    if(window.blocked_initial)window.browser->GetMainFrame()->LoadURL(window.page);
  }
  void AuxiliaryLoaded(CefRefPtr<CefBrowser> browser){
    const auto found=auxiliary_windows_.find(browser->GetIdentifier());
    if(found!=auxiliary_windows_.end() && found->second.access->allowed && gbrowser::helper::WindowPage(found->second.page,browser->GetMainFrame()->GetURL()))found->second.loaded=true;
  }
  void AuxiliaryClosed(CefRefPtr<CefBrowser> browser){
    const int id=browser->GetIdentifier();const auto found=auxiliary_windows_.find(id);
    if(found!=auxiliary_windows_.end()){found->second.access->allowed=false;if(found->second.query)found->second.query->Cancel();auxiliary_windows_.erase(found);}
    popups_.erase(id);
#ifdef STARRYFISH_SHELL_SMOKE
    ++helper_aux_closed_;
#endif
    CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->FinalizeClosedTabs();},CefRefPtr<Shell>(this)));
  }
  void AuxiliaryTerminated(CefRefPtr<CefBrowser> browser){
#ifdef STARRYFISH_SHELL_SMOKE
    helper_aux_terminations_.insert(browser->GetIdentifier());
#endif
    const auto found=auxiliary_windows_.find(browser->GetIdentifier());
    if(found==auxiliary_windows_.end())return;
    found->second.access->allowed=false;found->second.loaded=false;
    if(found->second.query)found->second.query->Cancel();
    browser->GetHost()->CloseBrowser(true);
  }
  void RevokeAuxiliary(int source=-1){
    std::vector<CefRefPtr<CefBrowser>> closing;
    for(auto& [id,window]:auxiliary_windows_)if(source<0 || window.source<0 || window.source==source){
      window.access->allowed=false;if(window.query)window.query->Cancel();closing.push_back(window.browser);
    }
    for(const auto& browser:closing)browser->GetHost()->CloseBrowser(true);
  }
  bool AuxiliaryDownload(CefRefPtr<CefBrowser> browser)const{
    const auto found=auxiliary_windows_.find(browser->GetIdentifier());return !closing_ && found!=auxiliary_windows_.end() && found->second.access->allowed &&
        gbrowser::helper::WindowPage(found->second.page,browser->GetMainFrame()->GetURL());
  }
  void SaveHelpers() {
    if(functions_)for(auto command:{TarouHelper,ArcarumHelper})PaintButton(controls_.at(command));
    std::string bytes="SF-MAC-HELPERS-1\n";
    for(const auto& pane:helpers_)bytes+=std::to_string(pane.visible)+" "+std::to_string(pane.floating)+" "+std::to_string(pane.width)+"\n";
    try{helper_settings_.Save(bytes);}catch(...){if(options_.smoke)exit_code=2;else Alert(@"助手布局未能确认保存。请重新启动后检查。");}
  }
  void HelperStatus(int index) {
    auto& pane=helpers_[index];
    const bool compact = index == 0 && options_.CompactTarouStatus();
    const bool connected = compact && pane.ready && !pane.failed;
    if (index == 0) FeatureMenuItem(DisconnectTarou).hidden = !connected;
    if (pane.status) {
      const char* detail = pane.failed ? "：未就绪，可重试或从文件菜单恢复" :
          pane.disconnected ? " · 已断开" : connected ? " · 已连接" :
          pane.ready ? "" : target_valid_ ? "：正在初始化" : "：等待主游戏";
      const auto text = std::string(index == 0 ? "太郎" : "肉鸽") + detail;
      pane.status->SetText(text);
      if (compact) {
        pane.status->SetAccessibleName(text);
        pane.status->SetTooltipText(connected ? "太郎通过调试接口读取游戏网络数据。可从“显示 → 功能”断开。" :
                                    pane.disconnected ? "点“重试”重新连接太郎" : "");
      }
    }
    if(pane.id<=0)return;
    auto found=tabs_.find(pane.id);if(found!=tabs_.end() && found->second.helper==index && found->second.view)found->second.view->SetVisible(!pane.failed && target_valid_);
  }
  void RequestHelperTarget() {
    if(!HelperGameCurrent() || tabs_.at(1).browser->IsLoading() || target_query_ || !target_document_ || !proxy_ || !proxy_->ready() || proxy_->busy())return;
    if(helper_origins_[0].empty() && helper_origins_[1].empty())return;
    target_query_=true;const auto serial=++target_serial_;const auto primary=tabs_.at(1).browser;
    const uint64_t epoch=tabs_.at(1).navigation_epoch;const auto frame=primary->GetMainFrame()->GetIdentifier().ToString();
    const auto generation=std::to_string(serial);
    auto value=CefValue::Create();value->SetString(proxy_url_);const auto expected=CefWriteJSON(value,JSON_WRITER_DEFAULT).ToString();
    const auto body=std::string(kTargetScript)+"("+generation+","+expected+","+std::to_string(primary_target_)+
      ");return await new Promise(resolve=>{let count=0;const poll=()=>{const reply=window.__gbrowserGameTarget;if(window.__gbrowserGameTargetGeneration!=="+generation+
      "){resolve('');return;}if(typeof reply==='string'){resolve(reply);return;}if(++count>=100){resolve('');return;}setTimeout(poll,25);};poll();});";
    if(!target_document_->Call(body,[this,serial,primary,epoch,frame](bool success,const std::string& result){
      if(serial!=target_serial_)return;target_query_=false;target_attempted_=true;
      if(!HelperGameCurrent() || tabs_.at(1).browser!=primary || tabs_.at(1).navigation_epoch!=epoch || primary->GetMainFrame()->GetIdentifier()!=frame)return;
      try {
                if(!success)throw std::runtime_error("target unavailable");
        auto value=CefValue::Create();value->SetString(result);
        const auto reply=gbrowser::helper::ParseTargetReply(CefWriteJSON(value,JSON_WRITER_DEFAULT).ToString(),serial);
        if(reply.reason || (primary_target_ && reply.id!=primary_target_))throw std::runtime_error("target unavailable");
        primary_target_=reply.id;target_valid_=true;
#ifdef STARRYFISH_SHELL_SMOKE
        if(options_.helper_fixture){if(!helper_target_){helper_target_=reply.id;std::cout<<"SHELL helper_target=1"<<std::endl;}else{const bool same=helper_target_==reply.id;smoke_display_checks_["helper_target_retained"]=same;std::cout<<"SHELL helper_target_retained="<<same<<std::endl;if(!same)exit_code=1;}}
#endif
        for(int i=0;i<2;++i){if(helpers_[i].visible && !helpers_[i].id && !helpers_[i].failed)CreateHelper(i);else BindHelper(i);HelperStatus(i);}
      }catch(...){target_valid_=false;for(int i=0;i<2;++i){helpers_[i].failed=helpers_[i].visible;HelperStatus(i);}}
      EnsureSecondary();ShowTabs();
    })) {target_query_=false;target_attempted_=true;}
  }
  void CreateHelper(int index) {
    auto& pane=helpers_[index];if(closing_ || pane.id || !pane.visible || !target_valid_ || helper_origins_[index].empty())return;
    if(index==0 && !tarou_binding_.MayCreate(primary_target_))return;
    const auto url=helper_origins_[index]+(index==0?"/src/views/sidePanel/main.html?"+std::to_string(primary_target_):"/src/panel/index.html");
    const int id=++next_id_;pane.id=id;pane.target=primary_target_;pane.ready=false;pane.failed=false;pane.disconnected=false;
    if(index==0)tarou_binding_.Begin(id,primary_target_);
    tabs_.emplace(id,Tab{id,false,false,false,url,index==0?"太郎":"肉鸽",nullptr,nullptr,nullptr});
    auto& tab=tabs_.at(id);tab.helper=index;
    tab.view=CefBrowserView::CreateBrowserView(new PageClient(this,id),url,CefBrowserSettings(),nullptr,CefRequestContext::GetGlobalContext(),new BrowserDelegate(this));
    CefWindow::CreateTopLevelWindow(new TabWindow(this,id,tab.view));PositionTabs();ShowTabs();
  }
  void HelperWindowContents(int id,CefRefPtr<CefWindow> window,CefRefPtr<CefBrowserView> view) {
    const int index=HelperIndex(id);if(index<0){window->AddChildView(view);return;}
    auto& pane=helpers_[index];CefBoxLayoutSettings column;column.horizontal=false;auto layout=window->SetToBoxLayout(column);
    auto header=CefPanel::CreatePanel(static_cast<CefWindowDelegate*>(this));pane.header=header;header->SetID(107+index);CefBoxLayoutSettings row;row.horizontal=true;row.between_child_spacing=4;
    row.inside_border_insets=CefInsets(4,6,4,6);auto buttons=header->SetToBoxLayout(row);
    pane.status=CefLabelButton::CreateLabelButton(static_cast<CefButtonDelegate*>(this),index==0?"太郎":"肉鸽");pane.status->SetEnabled(false);pane.status->SetTextColor(CEF_BUTTON_STATE_DISABLED,Colors().ink);pane.status->SetAccessibleName(index==0?"太郎助手状态":"肉鸽助手状态");
    header->AddChildView(pane.status);buttons->SetFlexForView(pane.status,1);
    Button(header,"↔",400+index*10,"拆出／停靠助手");Button(header,"宽度",401+index*10,"调整助手宽度");
    if(index==0)Button(header,"更新",404,"检查太郎正式版更新");
    Button(header,"重试",402+index*10,"重新加载助手");Button(header,"×",403+index*10,"隐藏助手");
    window->AddChildView(header);window->AddChildView(view);layout->SetFlexForView(view,1);
    window->SetTitle(index==0?"StarryFish 太郎":"StarryFish 肉鸽");HelperStatus(index);
    auto parent=NativeWindow(window_);auto native=NativeWindow(window);
    if(pane.floating && native.parentWindow)[native.parentWindow removeChildWindow:native];
    else if(!pane.floating && parent && native && native.parentWindow!=parent)[parent addChildWindow:native ordered:NSWindowAbove];
    if(pane.floating){auto area=contents_->GetBoundsInScreen();window->SetBounds(CefRect(area.x+24+index*36,area.y+24+index*36,pane.width,std::min(700,area.height)));}
  }
  void BindHelper(int index) {
    auto& pane=helpers_[index];const auto found=tabs_.find(pane.id);
    if(closing_ || !target_valid_ || !pane.visible || pane.failed || pane.disconnected || pane.ready || !pane.document || pane.document->busy() ||
       found==tabs_.end() || !found->second.completed_loads || found->second.closing || pane.target!=primary_target_)return;
    if(!pane.identity){
      if(pane.identity_query)return;
      const int id=pane.id;const auto browser=found->second.browser;
      const auto epoch=found->second.navigation_epoch;const auto frame=browser->GetMainFrame()->GetIdentifier().ToString();
      pane.identity_query=BrowserIdentityQuery::Start(browser,[this,index,id,browser,epoch,frame](std::optional<BrowserIdentity> identity){
        auto& pane=helpers_[index];const auto tab=tabs_.find(id);
        if(pane.id!=id || tab==tabs_.end() || tab->second.browser!=browser || tab->second.navigation_epoch!=epoch ||
            !browser->GetMainFrame() || browser->GetMainFrame()->GetIdentifier()!=frame)return;
        pane.identity_query=nullptr;
        if(!identity){pane.failed=true;HelperStatus(index);return;}
        pane.identity=std::move(identity);pane.identity_epoch=epoch;pane.identity_native_frame=frame;BindHelper(index);
      });return;
    }
    auto value=CefValue::Create();value->SetString(found->second.url);const auto url=CefWriteJSON(value,JSON_WRITER_DEFAULT).ToString();
    auto entries=CefListValue::Create();size_t n=0;
    for(const auto& entry:gbrowser::helper::WindowEntries(index==0?gbrowser::helper::WindowRole::Tarou:gbrowser::helper::WindowRole::Arcarum))
      if(helper_assets_[index] && helper_assets_[index]->count(entry.substr(0,entry.find('?'))))entries->SetString(n++,helper_origins_[index]+"/"+entry);
    auto allowed=CefValue::Create();allowed->SetList(entries);
    const auto binding="if("+std::string(kHelperWindowBindingScript)+"("+url+","+CefWriteJSON(allowed,JSON_WRITER_DEFAULT).ToString()+")!=='ready')return 'unknown';";
    const auto health="const health=await "+std::string(kHelperReadyScript)+"("+std::to_string(index)+","+std::to_string(pane.target)+","+url+");if(health!=='ready')return health;";
    const auto body=health+binding+(index==0?"return await "+std::string(kTarouDebuggerBindingScript)+"("+std::to_string(pane.target)+","+url+");":
      "if(await "+std::string(kArcarumWindowScript)+"("+url+")!=='ready')return 'unknown';await "+std::string(kArcarumBindingScript)+"("+std::to_string(pane.target)+","+url+");return window.__gbrowserArcarumBinding?.target==="+std::to_string(pane.target)+"?'ready':'unknown';");
    const int id=pane.id;const auto source=tabs_.at(1).browser;const auto epoch=tabs_.at(1).navigation_epoch;
    if(!pane.document->Call(body,[this,index,id,source,epoch](bool success,const std::string& result){
      auto& pane=helpers_[index];
      if(pane.id!=id || pane.failed || !target_valid_ || !HelperGameCurrent() || tabs_.at(1).browser!=source ||
          tabs_.at(1).navigation_epoch!=epoch || pane.target!=primary_target_)return;
      pane.ready=success && result=="ready";pane.failed=!pane.ready;
      if(pane.failed && index==0)tarou_binding_.PageFailed(id);HelperStatus(index);ShowTabs();
    })){pane.failed=true;HelperStatus(index);}
  }
  void DisconnectTarouSession() {
    auto& pane = helpers_[0];
    if (!options_.CompactTarouStatus() || !pane.ready || pane.failed || !pane.document ||
        pane.document->busy() || !target_valid_ || pane.target != primary_target_ || closing_) return;
    const auto body = "await chrome.debugger.detach({tabId:" + std::to_string(pane.target) +
                      "});return 'detached';";
    if (!pane.document->Call(body, [this, id = pane.id](bool success, const std::string& result) {
      auto& current = helpers_[0];
      if (closing_ || current.id != id) return;
      if (!success || result != "detached") {
        Alert(@"未能确认太郎已断开。退出 StarryFish 可结束连接。");
        return;
      }
      current.ready = false;
      current.disconnected = true;
      StopModel();
      RevokeAuxiliary(0);
      HelperStatus(0);
    })) Alert(@"未能断开太郎。请稍后重试。");
  }
  void ToggleHelper(int index) {
    auto& pane=helpers_[index];if(helper_origins_[index].empty()){if(!options_.smoke)Alert(@"请先从“文件”菜单联网安装助手，或从本地安装两份 ZIP，然后重新启动。");return;}
    const int before=DockedHelperWidth();pane.visible=!pane.visible;
    if(pane.visible && !pane.floating && !pane.id) {
      // Reserve the requested dock width before the browser document exists.
      const int temporary=pane.id;pane.id=-1;const bool fits=ResizeHelpers(before);pane.id=temporary;
      if(!fits)pane.floating=true;
    }else if(!ResizeHelpers(before)){pane.visible=!pane.visible;return;}
    if(pane.visible && !pane.id){pane.failed=false;if(index==0)tarou_binding_.Retry();}
    if(pane.visible){if(target_valid_)CreateHelper(index);else RequestHelperTarget();BindHelper(index);}
    PositionTabs();ShowTabs();SaveHelpers();SaveSettings();
  }
  void HelperCommand(int index,int action) {
    auto& pane=helpers_[index];auto found=tabs_.find(pane.id);if(pane.id<=0 || found==tabs_.end() || found->second.helper!=index)return;
    if(action==4 && index==0){InstallLatestHelpers(true);return;}
    if(action==3){if(pane.visible)ToggleHelper(index);return;}
    if(action==2){
      pane.retry=true;pane.failed=false;pane.ready=false;if(index==0)tarou_binding_.Retry();
      if(pane.document)pane.document->Detach();pane.document=nullptr;
      found->second.closing=true;if(index==0)tarou_binding_.Retire(pane.id);
      if(found->second.browser)found->second.browser->GetHost()->CloseBrowser(false);return;
    }
    if(action==1){
      if(options_.smoke)return;
      NSAlert* alert=[[[NSAlert alloc] init] autorelease];alert.messageText=@"助手宽度（240–1000）";
      NSTextField* field=[[[NSTextField alloc] initWithFrame:NSMakeRect(0,0,240,24)] autorelease];field.stringValue=[NSString stringWithFormat:@"%d",pane.width];alert.accessoryView=field;
      [alert addButtonWithTitle:@"应用"];[alert addButtonWithTitle:@"取消"];
      if([alert runModal]==NSAlertFirstButtonReturn){const auto text=std::string([field.stringValue UTF8String]);int width=0;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),width);
        if(parsed.ec!=std::errc{} || parsed.ptr!=text.data()+text.size() || width<240 || width>1000){Alert(@"请输入 240 到 1000 的整数。");return;}
        if(!SetHelperWidth(index,width))Alert(@"右侧空间不足，宽度保持不变。请缩小主窗口或先拆出助手。");
      }return;
    }
    if(action!=0 || !found->second.window)return;
    const int before=DockedHelperWidth();pane.floating=!pane.floating;
    if(!ResizeHelpers(before)){pane.floating=!pane.floating;if(!options_.smoke)Alert(@"右侧空间不足，请缩小主窗口后再停靠。");return;}
    auto native=NativeWindow(found->second.window);auto parent=NativeWindow(window_);
    if(pane.floating){if(native.parentWindow)[native.parentWindow removeChildWindow:native];}
    else if(native && parent && native.parentWindow!=parent)[parent addChildWindow:native ordered:NSWindowAbove];
    PositionTabs();ShowTabs();SaveHelpers();SaveSettings();
  }
  bool SetHelperWidth(int index,int width) {
    if(width<240 || width>1000)return false;auto& pane=helpers_[index];const int before=DockedHelperWidth(),old=pane.width;pane.width=width;
    if(!ResizeHelpers(before)){pane.width=old;return false;}
    const auto found=tabs_.find(pane.id);if(pane.floating && found!=tabs_.end() && found->second.helper==index && found->second.window){auto size=found->second.window->GetSize();size.width=width;found->second.window->SetSize(size);}
    PositionTabs();SaveHelpers();SaveSettings();return true;
  }

  void PrepareFirstTab() {
    tabs_.emplace(0,Tab{0,false,false,true,proxy_url_,"ZeroOmega controller",nullptr,nullptr,nullptr});
    tabs_.at(0).view=CefBrowserView::CreateBrowserView(new PageClient(this,0),proxy_url_,CefBrowserSettings(),nullptr,CefRequestContext::GetGlobalContext(),new BrowserDelegate(this));
  }
  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    window_ = window; window_->SetID(100); window_->SetTitle("StarryFish — 开发候选"); window_->SetSize(CefSize(width_, height_));
    CefBoxLayoutSettings vertical; vertical.horizontal = false;
    auto layout = window_->SetToBoxLayout(vertical);
    header_=CefPanel::CreatePanel(static_cast<CefWindowDelegate*>(this)); header_->SetID(104);
    body_=CefPanel::CreatePanel(nullptr);
    functions_=CefPanel::CreatePanel(static_cast<CefWindowDelegate*>(this)); functions_->SetID(106);
    toolbar_ = CefPanel::CreatePanel(static_cast<CefWindowDelegate*>(this)); toolbar_->SetID(101);
    tabs_bar_ = CefPanel::CreatePanel(static_cast<CefWindowDelegate*>(this)); tabs_bar_->SetID(102);
    contents_ = CefPanel::CreatePanel(static_cast<CefWindowDelegate*>(this)); contents_->SetID(103);
    window_->AddChildView(header_); window_->AddChildView(body_); layout->SetFlexForView(body_,1);
    header_->AddChildView(toolbar_); header_->AddChildView(tabs_bar_);
    body_->AddChildView(contents_); body_->AddChildView(functions_);
    CefBoxLayoutSettings horizontal; horizontal.horizontal = true; horizontal.between_child_spacing = 4;
    horizontal.inside_border_insets = CefInsets(6, 8, 6, 8);
    auto tools = toolbar_->SetToBoxLayout(horizontal);
    for(const auto& tool:kNavigationTools)Button(toolbar_,tool.label,tool.command,tool.help);
    address_ = CefTextfield::CreateTextfield(static_cast<CefTextfieldDelegate*>(this)); address_->SetAccessibleName("地址栏");
    address_->SetPlaceholderText("输入网址");address_->SetFontList(".AppleSystemUIFont, PingFang SC, 13px");
    toolbar_->AddChildView(address_); tools->SetFlexForView(address_, 1);
    for(const auto& tool:kGameTools)Button(functions_,tool.label,tool.command,tool.help);
    rail_space_=CefPanel::CreatePanel(nullptr);functions_->AddChildView(rail_space_);
    tabs_bar_->SetToBoxLayout(horizontal);
    add_ = Button(nullptr, "+", NewTab, "新建标签");
    add_overlay_=window_->AddOverlayView(add_,CEF_DOCKING_MODE_CUSTOM,true);
    ConfigureLayout(); InstallMenu(hide_loading_,cache_enabled_,hide_moba_,hide_secondary_menu_); ApplyTheme();
    window_->Show();PaintNativeFrame();CaptureTick();
    if (!options_.smoke) {
      try {
        update_setting_ = std::make_unique<AtomicState>(options_.root, "preview-update.state");
        if (const auto& value = update_setting_->bytes(); value) {
          if (*value != "AUTO\n" && *value != "MANUAL\n") throw StorageFailure();
          auto_preview_ = *value == "AUTO\n";
        }
      } catch (...) { update_setting_.reset(); }
      UpdatePreviewMenu();
      if (auto_preview_ && !InstalledPreview().empty()) CheckPreviewUpdate(true);
    }
    if (skill_enabled_) ApplyCooldown();
    CefWindow::CreateTopLevelWindow(new TabWindow(this,0,tabs_.at(0).view));
    if (options_.smoke) {
      CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<Shell> self) {
#ifdef STARRYFISH_SHELL_SMOKE
        if(self->options_.cleanup_fixture){self->CleanupSmoke(0,0);return;}
        if(self->options_.helper_fixture) {self->HelperSmoke(0,0);return;}
        if(self->options_.login_fixture){self->LoginSmoke(0,0);return;}
        if(self->options_.dual_fixture){self->DualRestoreSmoke(0,0);return;}
#endif
        self->Smoke(0, 0);
      }, CefRefPtr<Shell>(this)), 100);
      CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<Shell> self) {
        if (self->window_) { exit_code = 1; std::cout << "SHELL timeout=1" << std::endl; self->CloseAll(true); }
      }, CefRefPtr<Shell>(this)), 30000);
    }
  }
  CefSize GetPreferredSize(CefRefPtr<CefView> view) override {
    if (view->GetID() == 101) return CefSize(alternate_?900:320,44);
    if (view->GetID() == 102) return CefSize(220, 36);
    if (view->GetID() == 104) return CefSize(900,alternate_?80:44);
    if (view->GetID() == 106) return CefSize(76,160);
    if (view->GetID() == 107 || view->GetID() == 108) return CefSize(240,38);
    if (view->GetID() >= Back && view->GetID() <= Reload) return CefSize(28,30);
    if (view->GetID() >= 1000 || view->GetID() == NewTab) return CefSize(32, 28);
    for(const auto& tool:kGameTools)if(view->GetID()==tool.command) {
      const bool helper=tool.command==TarouHelper || tool.command==ArcarumHelper;
      return CefSize(alternate_?(helper?64:28):64,32);
    }
    return CefSize(44, 30);
  }
  CefSize GetMinimumSize(CefRefPtr<CefView> view) override {
    return view->GetID() == 100 ? CefSize(640, 480) : CefSize();
  }
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; }
  CefRect GetInitialBounds(CefRefPtr<CefWindow>) override { return CefRect(80,80,width_,height_); }
  CefRefPtr<CefWindow> ParentWindow() { return window_; }
  void TabWindowCreated(int id,CefRefPtr<CefWindow> window) { tabs_.at(id).window=window; }
  int MenuCut(int width) const {return dual_ && hide_secondary_menu_?gbrowser::panes::MenuCut(width,secondary_menu_width_):0;}
  CefRect GameBounds(bool secondary) const {
    if(!contents_) return {};
    auto area=contents_->GetBoundsInScreen();area.width=std::max(0,area.width-DockedHelperWidth());
    if(!dual_) return secondary?CefRect():area;
    const auto panes=gbrowser::panes::SplitGame({area.x,area.y,area.width,area.height},game_width_,
        hide_secondary_menu_?secondary_menu_width_:0);
    const auto& r=secondary?panes.secondary:panes.primary;
    return CefRect(r.x,r.y,r.width,r.height);
  }
  void PositionTabs() {
    if(!window_ || !contents_) return;
    for(auto& [id,tab]:tabs_) if(tab.window && !tab.window->IsClosed()) {
      if(tab.helper>=0) {
        const auto& pane=helpers_[tab.helper];if(!pane.floating)tab.window->SetBounds(HelperBounds(tab.helper));
        tab.window->Layout();std::vector<CefDraggableRegion> regions;
        if(pane.floating){CefDraggableRegion region;region.bounds=CefRect(0,0,std::max(0,tab.window->GetSize().width-210),32);region.draggable=true;regions.push_back(region);}
        tab.window->SetDraggableRegions(regions);continue;
      }
      const auto bounds=GameBounds(tab.secondary);
      if(bounds.width>0 && bounds.height>0) {
        tab.window->SetBounds(bounds);
        const int moba=hide_moba_?tab.moba_pixels:0,menu=tab.secondary?MenuCut(GameBounds(false).width):0;
        CefBoxLayoutSettings layout;layout.horizontal=true;layout.inside_border_insets=CefInsets(0,-moba,0,-menu);
        tab.window->SetToBoxLayout(layout)->SetFlexForView(tab.view,1);tab.window->Layout();
      }
    }
  }
  void ShowTabs() {
    for(auto& [id,tab]:tabs_) if(tab.window) {
      if(!tab.closing && (id==selected_ || (tab.secondary && dual_) || (tab.helper>=0 && helpers_[tab.helper].visible))) tab.window->Show();else tab.window->Hide();
    }
    RefreshCooldown();
  }
  void TabWindowDestroyed(int id) {
    auto found=tabs_.find(id); if(found==tabs_.end()) return;
    found->second.window=nullptr;
    FinalizeClosedTabs();
  }
  void OnLayoutChanged(CefRefPtr<CefView> view,const CefRect&) override {
    if(view->GetID()==103) PositionTabs();
    if(view->GetID()==102 || view->GetID()>=1000 || view->GetID()==NewTab) LayoutIconTabs();
  }
  bool CanClose(CefRefPtr<CefWindow>) override {
#ifdef STARRYFISH_SHELL_SMOKE
    std::cout<<"SHELL diagnostic_parent_close="<<closing_<<","<<tabs_.size()<<std::endl;
#endif
    if (!helper_installing_ && !login_client_ && tabs_.empty() && popups_.empty() && (!cache_ || cache_->Shutdown())) return true; CloseAll(false); return false;
  }
  void OnWindowDestroyed(CefRefPtr<CefWindow>) override { capture_server_.reset();capture_.Clear();add_overlay_=nullptr; window_ = nullptr; CefQuitMessageLoop(); }
  void OnWindowBoundsChanged(CefRefPtr<CefWindow>, const CefRect& bounds) override {
    width_ = std::clamp(bounds.width, 640, 10000); height_ = std::clamp(bounds.height, 480, 10000);
    PositionTabs(); LayoutIconTabs();
  }
  void OnButtonPressed(CefRefPtr<CefButton> button) override {
    if (button->GetID() >= 1000) Select(button->GetID() - 1000); else CommandAction(button->GetID());
  }
  void OnButtonStateChanged(CefRefPtr<CefButton> button) override { PaintButton(button); }
  bool OnKeyEvent(CefRefPtr<CefTextfield>, const CefKeyEvent& event) override {
    if (event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == 13) {
      const auto url = starryfish::browser::SubmittedAddress(address_->GetText().ToString());
      if (!url) return true;
      auto tab = Current();
      if(tab && tab->downloads) {OpenDownloadSource(*url);return true;}
      if (tab && tab->browser && Allowed(*url, tab->controller, false)) tab->browser->GetMainFrame()->LoadURL(*url);
      return true;
    }
    return Key(event);
  }
  void EditGameKeys() {
    if (!key_settings_) {
      Alert(@"快捷键配置无法读取，已停用并保留原文件。");
      return;
    }
    auto next = EditBindings(bindings_);
    if (!next || closing_ || *next == bindings_) return;
    try {
      key_settings_->Save(gbrowser::characters::Encode(*next));
      bindings_ = *next;
    } catch (...) {
      Alert(@"无法确认保存快捷键，当前键位未更改。请重新启动后检查。");
    }
  }
  void CancelGameKeys(int id) {
    auto tab = tabs_.find(id);
    if (tab != tabs_.end() && tab->second.browser && game_keys_.Owns(tab->second.browser->GetIdentifier()))
      game_keys_.Cancel();
  }
  std::optional<cef::GameKeys::Surface> KeySurface(int id, CefRefPtr<CefBrowser> browser, uint64_t epoch) {
    if (closing_ || !window_ || options_.smoke || !bindings_.master || login_client_ || helper_installing_ ||
        !browser->IsValid() || command_view_ != id) return {};
    auto found = tabs_.find(id);
    if (found == tabs_.end()) return {};
    const auto& tab = found->second;
    if (tab.controller || tab.downloads || tab.helper >= 0 || tab.closing || tab.closed ||
        tab.browser != browser || tab.navigation_epoch != epoch || !tab.window || tab.window->IsClosed() ||
        (tab.secondary ? !dual_ || id != secondary_id_ : id != selected_) ||
        !tab.view || !tab.view->IsVisible() || !tab.view->HasFocus()) return {};
    const auto clip = GameBounds(tab.secondary);
    if (tab.window->GetBoundsInScreen() != clip) return {};
    return ReadGameWindow(NativeWindow(tab.window), tab.view->GetBoundsInScreen(), clip);
  }
  bool GameKey(int id, CefRefPtr<CefBrowser> browser, const CefKeyEvent& event) {
    if (!bindings_.master || options_.smoke || !browser || event.type != KEYEVENT_RAWKEYDOWN) return false;
    auto found = tabs_.find(id);
    if (found == tabs_.end() || found->second.browser != browser) return false;
    const auto epoch = found->second.navigation_epoch;
    auto self = CefRefPtr<Shell>(this);
    return game_keys_.OnKey(browser, event, bindings_, [self, id, browser, epoch] {
      return self->KeySurface(id, browser, epoch);
    }, [self, id](const auto& surface, int x, int y, bool click) {
      auto current = self->tabs_.find(id);
      return current != self->tabs_.end() &&
             SendGamePointer(NativeWindow(current->second.window), surface, x, y, click);
    });
  }
  bool Key(const CefKeyEvent& event) {
    if (event.type != KEYEVENT_RAWKEYDOWN) return false;
    const bool shift = (event.modifiers & EVENTFLAG_SHIFT_DOWN) != 0;
    if ((event.modifiers & EVENTFLAG_CONTROL_DOWN) && event.windows_key_code == 9) {
      CommandAction(shift ? PreviousTab : NextTab); return true;
    }
    if (event.modifiers & (EVENTFLAG_ALT_DOWN | EVENTFLAG_CONTROL_DOWN)) return false;
    const bool primary = (event.modifiers & EVENTFLAG_COMMAND_DOWN) != 0;
    if (!primary && event.windows_key_code != 0x72 && event.windows_key_code != 0x74) return false;
    // Cocoa keeps its bracket, download and primary-modifier conventions.
    const int key = event.windows_key_code;
    if (key == 'J' && shift) { CommandAction(Downloads); return true; }
    if (key == 0xdb) { CommandAction(shift ? PreviousTab : Back); return true; }
    if (key == 0xdd) { CommandAction(shift ? NextTab : Forward); return true; }
    using starryfish::browser::Shortcut;
    switch (starryfish::browser::MatchShortcut(key, primary, shift, false)) {
      case Shortcut::NewTab: CommandAction(NewTab); break;
      case Shortcut::CloseTab: CommandAction(CloseTab); break;
      case Shortcut::Address: CommandAction(Address); break;
      case Shortcut::Reload: CommandAction(Reload); break;
      case Shortcut::ReloadFresh: CommandAction(ReloadFresh); break;
      case Shortcut::Find: CommandAction(Find); break;
      case Shortcut::FindNext: CommandAction(FindNext); break;
      case Shortcut::FindPrevious: CommandAction(FindPrevious); break;
      case Shortcut::ZoomIn: CommandAction(ZoomIn); break;
      case Shortcut::ZoomOut: CommandAction(ZoomOut); break;
      case Shortcut::ZoomReset: CommandAction(ZoomReset); break;
      default: return false;
    }
    return true;
  }
  int HitTab(int x,int y) const {
    if(!tabs_bar_ || !window_) return 0;
    const auto bounds=tabs_bar_->GetBoundsInScreen();
    std::vector<int> ids; for(const auto& [id,tab]:tabs_) if(tab.button) ids.push_back(id);
    const gbrowser::icon_tabs::Layout layout(std::max(0,bounds.width-48),bounds.height,ids.size());
    const int index=layout.Hit(x-bounds.x-6,y-bounds.y);
    return index<0?0:ids[static_cast<size_t>(index)];
  }
  bool MiddlePointer(bool down,bool up,int x,int y) {
    const int hit=HitTab(x,y);
    if(down) { middle_pressed_=hit; return hit!=0; }
    if(up) {
      const int pressed=middle_pressed_; middle_pressed_=0;
      if(pressed && pressed==hit) CloseTabId(hit);
      return pressed!=0;
    }
    return false;
  }
  bool NativeEvent(NSEvent* event) {
    if(event.type!=NSEventTypeOtherMouseDown && event.type!=NSEventTypeOtherMouseUp && event.type!=NSEventTypeLeftMouseDown && event.type!=NSEventTypeRightMouseDown) return false;
    game_keys_.Cancel();
    if(!window_ || [NSApp modalWindow] || closing_) { middle_pressed_=0; return false; }
    if(skill_overlay_ && skill_overlay_->Owns((__bridge void*)event.window)) return false;
    id handle=(__bridge id)window_->GetWindowHandle();
    NSWindow* parent=[handle isKindOfClass:[NSWindow class]]?handle:([handle isKindOfClass:[NSView class]]?[handle window]:nil);
    bool ours=event.window==parent;
    for(const auto& [view_id,tab]:tabs_) if(tab.window && !tab.closing && (view_id==selected_ || (dual_ && tab.secondary))) {
      id child=(__bridge id)tab.window->GetWindowHandle();
      NSWindow* native=[child isKindOfClass:[NSWindow class]]?child:([child isKindOfClass:[NSView class]]?[child window]:nil);
      if(event.window==native) ours=true;
    }
    if(!ours) { if(event.type==NSEventTypeOtherMouseUp) middle_pressed_=0; return false; }
    const NSPoint screen=[event.window convertPointToScreen:event.locationInWindow];
    const auto y=NSMaxY(NSScreen.screens.firstObject.frame)-screen.y;
    if(event.type==NSEventTypeLeftMouseDown || event.type==NSEventTypeRightMouseDown) {PointerInput(static_cast<int>(screen.x),static_cast<int>(y));return false;}
    if(event.buttonNumber==2) {
      return MiddlePointer(event.type==NSEventTypeOtherMouseDown,event.type==NSEventTypeOtherMouseUp,static_cast<int>(screen.x),static_cast<int>(y));
    }
    if(event.type==NSEventTypeOtherMouseDown && (event.buttonNumber==3 || event.buttonNumber==4)) {
      PointerInput(static_cast<int>(screen.x),static_cast<int>(y));
      CommandAction(event.buttonNumber==3?Back:Forward); return true;
    }
    return false;
  }
  bool Allowed(const std::string& url, bool controller, bool popup, bool downloads=false) const {
    if(downloads) return DownloadsUrl(url);
    if (url == "about:blank") return true;
    if (controller) return url == proxy_url_ || url.rfind(proxy_url_+"#",0)==0;
    if (options_.smoke) {
#ifdef STARRYFISH_SHELL_SMOKE
      if(DisplayFixtureUrl(url)) return true;
      if(options_.helper_fixture && (url==helper_origins_[0]+"/src/views/sidePanel/main.html?"+std::to_string(helper_target_) ||
          url==helper_origins_[1]+"/src/panel/index.html")) return true;
#endif
      return url.rfind(options_.fixture_origin + "/", 0) == 0;
    }
    if (popup) return gbrowser::IsGbfLoginUrl(url) || (gbrowser::IsGbfPageUrl(url) && !gbrowser::IsGbfLoginUrl(url));
    return gbrowser::IsBrowserNetworkUrl(url);
  }
  std::function<bool(const std::string&)> ResourcePolicy() const {
    // IO callbacks may outlive the closed window. Capture only immutable policy.
    return [extension=proxy_url_.substr(0,proxy_url_.rfind('/')+1),smoke=options_.smoke,origin=options_.fixture_origin,helpers=helper_origins_
        ](const std::string& url) {
      if(url=="about:blank" || url.rfind(extension,0)==0) return true;
      for(const auto& helper:helpers)if(!helper.empty() && url.rfind(helper+"/",0)==0)return true;
      if(smoke) {
#ifdef STARRYFISH_SHELL_SMOKE
        if(DisplayFixtureUrl(url)) return true;
#endif
        return url.rfind(origin+"/",0)==0;
      }
      return gbrowser::IsBrowserNetworkUrl(url) || url.rfind("data:",0)==0 || url.rfind("blob:https://",0)==0 || url.rfind("blob:http://",0)==0;
    };
  }
  struct LoginIntent {
    int tab=0;gbrowser::login::Resume<char> state;std::string frame;CefRefPtr<CefBrowser> source;
  };
  bool LoginCurrent(const LoginIntent& intent)const{
    const auto found=tabs_.find(intent.tab);
    if(closing_ || found==tabs_.end() || found->second.closing || !found->second.browser || !intent.source || !found->second.browser->IsSame(intent.source) ||
        (intent.tab!=selected_ && !(dual_ && found->second.secondary)))return false;
    const auto frame=intent.source->GetMainFrame();
    return frame && frame->IsValid() && frame->GetIdentifier()==intent.frame &&
        intent.state.SameSource(intent.source->GetIdentifier(),found->second.navigation_epoch,login_attempt_,frame->GetURL().ToString());
  }
  void CancelLoginProbe(){if(login_probe_)login_probe_->Cancel();login_probe_=nullptr;}
  void ResumeLogin(LoginIntent intent){
    if(login_client_ || !LoginCurrent(intent) || !gbrowser::login::ResumeEntry<char>(intent.state.source))return;
    CancelLoginProbe();
    login_probe_=LoginChannelProbe::Start(intent.source,[self=CefRefPtr<Shell>(this),intent]{return !self->login_client_ && self->LoginCurrent(intent);},
        [self=CefRefPtr<Shell>(this),intent](bool visible){
      if(intent.state.attempt!=self->login_attempt_)return;self->login_probe_=nullptr;
#ifdef STARRYFISH_SHELL_SMOKE
      ++self->smoke_login_probe_results_;
#endif
      if(!visible || self->login_client_ || !self->LoginCurrent(intent))return;
#ifdef STARRYFISH_SHELL_SMOKE
      ++self->smoke_login_reloads_;self->smoke_login_grace_&=std::chrono::steady_clock::now()-self->smoke_login_last_close_>=std::chrono::milliseconds(700);
#endif
      ++self->login_attempt_;intent.source->Reload();
    });
  }
  bool PrepareLogin(int source,int popup,CefRefPtr<CefBrowser> browser,CefRefPtr<CefFrame> frame,const std::string& target,bool gesture,CefRefPtr<CefClient>& client){
    const auto found=tabs_.find(source);
    if(closing_ || login_client_ || login_attempt_==UINT64_MAX || found==tabs_.end() || found->second.closing || found->second.controller ||
        found->second.helper>=0 || found->second.downloads || !found->second.browser || !found->second.browser->IsSame(browser) || !frame->IsMain() ||
        frame->GetIdentifier()!=browser->GetMainFrame()->GetIdentifier() || (source!=selected_ && !(dual_ && found->second.secondary)) ||
        !gbrowser::IsGbfLoginPopup(gbrowser::RunMode::GbfOpenNetwork,frame->GetURL(),target,gesture))return false;
#ifdef STARRYFISH_SHELL_SMOKE
    if(options_.smoke && !options_.login_fixture)return false;
#endif
    CancelLoginProbe();++login_attempt_;login_popup_id_=popup;
    LoginIntent intent{source,{static_cast<uint64_t>(browser->GetIdentifier()),found->second.navigation_epoch,login_attempt_,frame->GetURL()},frame->GetIdentifier(),browser};
    login_intent_=intent;LoginCallbacks callbacks;
#ifdef STARRYFISH_SHELL_SMOKE
    callbacks.synthetic=options_.login_fixture;
#endif
    callbacks.source_current=[self=CefRefPtr<Shell>(this),intent]{return self->LoginCurrent(intent);};
    callbacks.created=[self=CefRefPtr<Shell>(this),intent](CefRefPtr<CefBrowser> popup,bool valid){
#ifdef STARRYFISH_SHELL_SMOKE
      ++self->smoke_login_created_;self->smoke_login_native_proof_&=valid;
#endif
      self->popups_[popup->GetIdentifier()]=popup;
      if(!valid || self->closing_ || intent.state.attempt!=self->login_attempt_)popup->GetHost()->CloseBrowser(true);
    };
    callbacks.closed=[self=CefRefPtr<Shell>(this),intent](CefRefPtr<CefBrowser> popup,bool resume){
#ifdef STARRYFISH_SHELL_SMOKE
      ++self->smoke_login_closed_;self->smoke_login_last_close_=std::chrono::steady_clock::now();
#endif
      self->popups_.erase(popup->GetIdentifier());
      if(self->login_intent_.state.attempt==intent.state.attempt){self->login_client_=nullptr;self->login_popup_id_=-1;
        if(resume && !self->closing_)CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,LoginIntent intent){self->ResumeLogin(std::move(intent));},self,intent),750);
      }
      CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->FinalizeClosedTabs();},self));
    };
    callbacks.before_unload=[self=CefRefPtr<Shell>(this)](bool reload,CefRefPtr<CefJSDialogCallback> callback){return ConfirmLeave(self.get(),reload,callback);};
    login_client_=new LoginClient(browser,target,std::move(callbacks));client=login_client_;return true;
  }
  void AbortLogin(int browser,int popup){
    if(!login_client_ || login_client_->browser() || login_popup_id_!=popup || login_intent_.state.generation!=static_cast<uint64_t>(browser))return;
    login_client_->Invalidate();login_client_=nullptr;login_intent_={};login_popup_id_=-1;
    CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->FinalizeClosedTabs();},CefRefPtr<Shell>(this)));
  }
#ifdef STARRYFISH_SHELL_SMOKE
  bool IsLoginFixture()const{return options_.login_fixture;}
#endif
  struct BookmarkPopup {int source,popup,opener;uint64_t epoch;std::string url;CefRefPtr<CefClient> client;};
  bool BookmarkCurrent(const BookmarkPopup& pending) const {
    const auto found=tabs_.find(pending.source);
    return !closing_ && proxy_ && proxy_->ready() && !proxy_->busy() && proxy_->verified() && found!=tabs_.end() &&
        !found->second.closing && !found->second.controller && found->second.browser &&
        found->second.browser->GetIdentifier()==pending.opener && found->second.cache_view->epoch==pending.epoch &&
        found->second.browser->GetMainFrame()->GetURL()==pending.url;
  }
  int PrepareBookmark(int source,int popup,CefRefPtr<CefBrowser> browser,CefRefPtr<CefFrame> frame,const std::string& target,bool gesture,CefRefPtr<CefClient>& client) {
    if(!options_.scripts.enabled.bookmarks) return 0;
    const auto found=tabs_.find(source);
    if(found==tabs_.end() || (source!=selected_ && !(dual_ && source==secondary_id_)) || !browser || !frame ||
        !gbrowser::bookmark::IsNavigation(gbrowser::RunMode::GbfOpenNetwork,frame->GetURL(),target,gesture,frame->IsMain()) ||
        !Allowed(target,false,false) || std::count_if(tabs_.begin(),tabs_.end(),[](const auto& entry){return bool(entry.second.button);})>=16) return 0;
    BookmarkPopup pending{source,popup,browser->GetIdentifier(),found->second.cache_view->epoch,frame->GetURL(),nullptr};
    if(!BookmarkCurrent(pending)) return 0;
    const int id=++next_id_;tabs_.emplace(id,Tab{id,false,false,false,target,"书签",nullptr,nullptr,nullptr});
    auto& tab=tabs_.at(id);tab.button=Button(nullptr,"○",1000+id,"书签");SetTabIcon(tab,nullptr);
    tab.overlay=window_->AddOverlayView(tab.button,CEF_DOCKING_MODE_CUSTOM,true);
    pending.client=new PageClient(this,id);client=pending.client;
    bookmark_popups_.emplace(id,std::move(pending));LayoutIconTabs();return id;
  }
  void AbortBookmark(int opener,int popup) {
    for(auto it=bookmark_popups_.begin();it!=bookmark_popups_.end();) {
      if(it->second.opener==opener && (popup<0 || it->second.popup==popup)) {
        auto tab=tabs_.find(it->first);
        if(tab!=tabs_.end() && tab->second.browser) {tab->second.closing=true;UpdateCacheView(tab->second);++it;}
        else {if(tab!=tabs_.end()) tab->second.closed=true;it=bookmark_popups_.erase(it);}
      } else ++it;
    }
    CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->FinalizeClosedTabs();},CefRefPtr<Shell>(this)));
  }
  bool AttachBookmark(CefRefPtr<CefBrowserView> view) {
    const auto browser=view->GetBrowser();if(!browser) return false;
    // Chrome Views can call this before OnAfterCreated; bind the original client.
    for(auto& [id,tab]:tabs_) if(bookmark_popups_.count(id) && bookmark_popups_.at(id).client==browser->GetHost()->GetClient()) {
      const bool current=BookmarkCurrent(bookmark_popups_.at(id));bookmark_popups_.erase(id);
      tab.browser=browser;tab.view=view;CefWindow::CreateTopLevelWindow(new TabWindow(this,id,view));
      if(!current || tab.closing) {tab.closing=true;UpdateCacheView(tab);browser->GetHost()->CloseBrowser(true);}
      else {PositionTabs();ShowTabs();LayoutIconTabs();}
      return true;
    }
    return false;
  }
  bool IsDownloads(int id) const {auto found=tabs_.find(id);return found!=tabs_.end() && found->second.downloads;}
  bool DownloadAllowed(int id,bool popup) const {auto found=tabs_.find(id);return !closing_ && (popup || (found!=tabs_.end() && !found->second.closing));}
  void DownloadUnavailable() {if(options_.smoke) exit_code=1;else Alert(@"下载保存设置不可用，本次下载已取消。");}
  void OpenDownloads() {
    for(const auto& [id,tab]:tabs_) if(tab.downloads && !tab.closing) {Select(id);return;}
    AddTab(kDownloadsUrl,false,false,true);
  }
  void OpenDownloadSource(const std::string& url) {if(Allowed(url,false,false)) AddTab(url,false);}
  bool IsController(int id) const { auto found=tabs_.find(id); return found!=tabs_.end() && found->second.controller; }
  void Created(int id, bool popup, CefRefPtr<CefBrowser> browser) {
#ifdef STARRYFISH_SHELL_SMOKE
    std::cout<<"SHELL diagnostic_created="<<id<<","<<browser->GetIdentifier()<<std::endl;
#endif
    if (popup) { popups_[browser->GetIdentifier()] = browser; return; }
    if (id < 0) {
      popups_[browser->GetIdentifier()] = browser;
      CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> extra) { extra->GetHost()->CloseBrowser(true); }, browser));
      return;
    }
    auto found = tabs_.find(id);
    if (found == tabs_.end()) { popups_[browser->GetIdentifier()]=browser;browser->GetHost()->CloseBrowser(true); return; }
    found->second.browser = browser;
    if(id==0 && !closing_) {
      zoom_document_=new HelperDocument(browser,proxy_url_);
      if(!helper_origins_[0].empty() || !helper_origins_[1].empty())target_document_=new HelperDocument(browser,proxy_url_);
      try { proxy_=new ProxyController(browser,options_.profiles->OpenProfile(options_.profiles->selected()),proxy_url_,options_.proxy_setup,
          [this](ProxyController::Event event){ ProxyEvent(event); }); }
      catch(...) { if(options_.smoke) exit_code=2; }
    }
    if(found->second.helper>=0 && !closing_){auto& pane=helpers_[found->second.helper];pane.document=new HelperDocument(browser,found->second.url);}
    if (closing_ || found->second.closing) browser->GetHost()->CloseBrowser(false);
    else {
      UpdateChrome();
      // Chrome may finish attaching the BrowserView after its Window was shown.
      CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,int id){
        const auto tab=self->tabs_.find(id);
        if(!self->closing_ && tab!=self->tabs_.end() && tab->second.browser && !tab->second.closing){self->PositionTabs();self->ShowTabs();}
      },CefRefPtr<Shell>(this),id));
    }
  }
  void Closed(int id, bool popup, int browser_id) {
    if (game_keys_.Owns(browser_id)) game_keys_.Cancel();
    search_.End(browser_id);
    if(id==login_intent_.tab && login_client_ && !popup){login_client_->Invalidate();if(login_client_->browser())login_client_->browser()->GetHost()->CloseBrowser(true);}
    AbortBookmark(browser_id,-1);bookmark_popups_.erase(id);popups_.erase(browser_id);
#ifdef STARRYFISH_SHELL_SMOKE
    std::cout<<"SHELL diagnostic_closed="<<id<<","<<popup<<","<<closing_<<","<<browser_id<<std::endl;
#endif
    if(!popup && (id==0 || id==1)){
      ++target_serial_;target_query_=false;target_valid_=false;
      if(target_document_)target_document_->Navigation();
      for(int i=0;i<2;++i){helpers_[i].ready=false;HelperStatus(i);}
    }
    if(id==0 && !popup) {if(target_document_){target_document_->Detach();target_document_=nullptr;}if(zoom_document_){zoom_document_->Detach();zoom_document_=nullptr;}if(proxy_){proxy_->Detach();proxy_=nullptr;}}
    if (popup || id < 0) popups_.erase(browser_id);
    else {
      auto found = tabs_.find(id);
      if (found != tabs_.end()) {
        if(found->second.game_ui) {found->second.game_ui->Detach();found->second.game_ui=nullptr;}
        if(found->second.cooldown) {found->second.cooldown->Detach();found->second.cooldown=nullptr;}
        found->second.cache_view->allowed=false;++found->second.cache_view->epoch;found->second.browser=nullptr; found->second.closed=true;
      }
    }
    CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->FinalizeClosedTabs();},CefRefPtr<Shell>(this)));
  }
  void FinalizeClosedTabs() {
    for(auto it=tabs_.begin();it!=tabs_.end();) {
      if(it->second.closed && !it->second.window) {
        if(it->second.helper>=0){const int index=it->second.helper;auto& pane=helpers_[index];
          if(pane.document)pane.document->Detach();pane.document=nullptr;if(pane.identity_query)pane.identity_query->Cancel();pane.identity_query=nullptr;pane.identity.reset();pane.status=nullptr;pane.header=nullptr;
          if(index==0)tarou_binding_.Closed(it->first,!it->second.closing);
          const int before=DockedHelperWidth();pane.id=0;pane.ready=false;
          HelperStatus(index);
          if(!pane.retry && !closing_){pane.visible=false;pane.failed=true;ResizeHelpers(before);SaveHelpers();}
        }
        if(it->first==secondary_id_) {secondary_id_=0;pointer_game_=command_view_=selected_;} if(it->second.overlay) it->second.overlay->Destroy(); it=tabs_.erase(it); }
      else ++it;
    }
    if(!closing_)for(int i=0;i<2;++i)if(helpers_[i].retry && !helpers_[i].id){helpers_[i].retry=false;CreateHelper(i);}
    if(!tabs_.count(selected_)) for(auto& [id,tab]:tabs_) if(tab.button && !tab.closing) { Select(id); break; }
    // Keep the primary page and controller while another page can cancel closing.
    if(closing_ && !login_client_ && popups_.empty() && tabs_.count(1) &&
        std::all_of(tabs_.begin(),tabs_.end(),[](const auto& tab){return tab.first==0 || tab.first==1;})){
      auto& primary=tabs_.at(1);if(primary.browser && !primary.closing){primary.closing=true;UpdateCacheView(primary);primary.browser->GetHost()->CloseBrowser(false);}
    }
    if(closing_ && !login_client_ && popups_.empty() && tabs_.size()==1 && tabs_.count(0)){
      auto& controller=tabs_.at(0);if(controller.browser && !controller.closing){controller.closing=true;UpdateCacheView(controller);controller.browser->GetHost()->CloseBrowser(true);}
    }
    if (closing_ && !login_client_ && tabs_.empty() && popups_.empty()) {
      if(cache_ && !cache_->Shutdown()) {
        CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->FinalizeClosedTabs();},CefRefPtr<Shell>(this)),25);return;
      }
#ifdef STARRYFISH_SHELL_SMOKE
      if(options_.cleanup_fixture){const bool drained=cache_ && cache_->stats().writes==8;std::cout<<"CLEANUP cache_drained="<<drained<<"\nCLEANUP browsers_closed="<<(tabs_.empty() && popups_.empty() && !login_client_)<<std::endl;if(!drained)exit_code=1;}
#endif
      try {
        SaveSettings();
        if (!switch_profile_.empty()) { EnsureBundledExtensionIdentity(*options_.profiles->OpenProfile(switch_profile_)); options_.profiles->Activate(switch_profile_); restart_requested = true; }
        if (pending_scripts_) {
          try {
            options_.scripts.Save(*pending_scripts_);
            restart_requested = true;
          } catch (...) {
            Alert(@"未能写入书签与汉化设置，请重新启动后检查。");
            exit_code = 2;
          }
          pending_scripts_.reset();
        }
        if(helper_restart_)restart_requested=true;
        if (!exit_code && !restart_requested && !cleanup_on_close_ && cleanup_remnant_.empty())
          requested_update = std::move(pending_update_);
        if (!exit_code && !restart_requested && !cleanup_on_close_ && cleanup_remnant_.empty() && pending_export_) {
          requested_export = std::move(pending_export_);
          restart_requested = true;
        }
        if(cleanup_on_close_){cleanup_requested=true;restart_requested=false;}
        if(!cleanup_remnant_.empty()){cleanup_remnant_requested=cleanup_remnant_;cleanup_cancellation_requested=cleanup_cancellation_;restart_requested=false;}
      } catch (...) { exit_code = 2; }
      if (window_) window_->Close();
    } else if (window_) { window_->Layout(); LayoutIconTabs(); EnsureSecondary(); }
  }
  void AddressChanged(int id, const std::string& url) {
    if(id==login_intent_.tab && url!=login_intent_.state.source){CancelLoginProbe();if(login_client_)login_client_->SourceNavigation();}
    auto found=tabs_.find(id); if(found==tabs_.end()) return;
    auto& tab=found->second;
    if (tab.url != url) CancelGameKeys(id);
    if(tab.url.substr(0,tab.url.find('#'))!=url.substr(0,url.find('#'))) {
      ++tab.icon_epoch; tab.icon_url.clear(); tab.has_icon=false;
      if(tab.button)SetTabIcon(tab,nullptr);
    }
    tab.url=url;UpdateCacheView(tab);
    const auto route=gbrowser::cooldown::BattleRoute(url);
    if(tab.battle_route!=route) {tab.battle_route=route;if(tab.cooldown) tab.cooldown->Reset();}
    ConfigureCooldown(id);RefreshCooldown();
    if(id==selected_ || id==command_view_) UpdateChrome(id==selected_);
    if(id==1){RequestHelperTarget();EnsureSecondary();}
  }
  void TitleChanged(int id, const std::string& title) { auto found=tabs_.find(id); if(found!=tabs_.end()) { found->second.title=title; if(found->second.button) { found->second.button->SetTooltipText(title); found->second.button->SetAccessibleName(title); } } }
  void Loading(int id,bool loading) {
    UpdateChrome();
    if(id==1 && !loading){RequestHelperTarget();EnsureSecondary();}

    if(id==0 && !loading && !main_started_ && !closing_ && tabs_.at(0).browser) {
      const auto url=tabs_.at(0).browser->GetMainFrame()->GetURL().ToString();
      if(url==proxy_url_ || url.rfind(proxy_url_+"#",0)==0) {
        auto home=options_.home;
#ifdef STARRYFISH_SHELL_SMOKE
        if(options_.dual_fixture)home+=options_.dual_fixture==3?"/ordinary":"#restart";
#endif
        main_started_=true;AddTab(home,true);
      }
    }
  }
  void Favicon(int id,const std::vector<CefString>& urls) {
    auto found=tabs_.find(id); if(found==tabs_.end() || !found->second.button || found->second.closing) return;
    std::string url;
    for(const auto& candidate:urls) if(candidate.length()<=4096 && gbrowser::IsBrowserNetworkUrl(candidate.ToString()) && ResourcePolicy()(candidate.ToString())) { url=candidate; break; }
    auto& tab=found->second; if(url.empty() || url==tab.icon_url) return;
    tab.icon_url=url; ++tab.icon_epoch; FetchIcon(id);
  }
  void FetchIcon(int id) {
    auto found=tabs_.find(id); if(found==tabs_.end()) return;
    auto& tab=found->second;
    if(closing_ || tab.closing || !tab.browser || tab.icon_pending || tab.icon_url.empty()) return;
    tab.icon_pending=true; const auto epoch=tab.icon_epoch;
    tab.browser->GetHost()->DownloadImage(tab.icon_url,true,16,false,new ImageCallback([self=CefRefPtr<Shell>(this),id,epoch](CefRefPtr<CefImage> image) {
      auto found=self->tabs_.find(id); if(found==self->tabs_.end()) return;
      auto& tab=found->second; tab.icon_pending=false;
      if(self->closing_ || tab.closing) return;
      if(tab.icon_epoch!=epoch) { self->FetchIcon(id); return; }
      if(image && !image->IsEmpty() && image->GetWidth()<=16 && image->GetHeight()<=16) {
        tab.has_icon=true; self->SetTabIcon(tab,image);
        self->LayoutIconTabs();
      }
    }));
  }
  void UpdateChrome(bool address=false) {
    auto tab = Current(); if (!tab || !address_) return;
    if(address) address_->SetText(tab->url);
    const auto side = tabs_.find(command_view_);
    if (dual_ && side != tabs_.end() && side->second.secondary && !side->second.closing)
      tab = &side->second;
    const bool history = gbrowser::CopyableGameRoute<char>(tab->url);
    controls_[Back]->SetEnabled(tab->browser && (history || tab->browser->CanGoBack()));
    controls_[Forward]->SetEnabled(tab->browser && (history || tab->browser->CanGoForward()));
  }
  void CancelClose() { pending_export_.reset(); pending_update_.reset(); pending_scripts_.reset(); const bool was_closing=closing_;cleanup_remnant_.clear();cleanup_cancellation_=false;cleanup_on_close_=false;closing_ = false; middle_pressed_=0; switch_profile_.clear();helper_restart_=false; for (auto& [id, tab] : tabs_) {tab.closing = false;UpdateCacheView(tab);} if(was_closing && proxy_)proxy_->DocumentReady();UpdateCacheNetwork(); }
  void CloseTabId(int id) {
#ifdef STARRYFISH_SHELL_SMOKE
    std::cout<<"SHELL diagnostic_close_tab="<<id<<std::endl;
#endif
    auto found=tabs_.find(id); if(found==tabs_.end()) return;
    auto& tab=found->second;
    if(tab.button && !tab.fixed && !tab.closing) { tab.closing=true;UpdateCacheView(tab); if(tab.browser) tab.browser->GetHost()->CloseBrowser(false); }
  }
  void CloseAll(bool force) {
    StopModel();
    game_keys_.Cancel();
    if(helper_installing_){helper_close_requested_=true;helper_force_close_|=force;return;}
#ifdef STARRYFISH_SHELL_SMOKE
    std::cout<<"SHELL diagnostic_close_all="<<force<<std::endl;
#endif
    closing_ = true;capture_.Stop();UpdateCacheNetwork();
    CancelLoginProbe();
    ++target_serial_;target_query_=false;if(target_document_)target_document_->Navigation();
    for(auto& pane:helpers_)if(pane.document)pane.document->Navigation();
    RefreshCooldown();
    if(proxy_) proxy_->Navigation();if(zoom_document_)zoom_document_->Navigation();
    std::vector<CefRefPtr<CefBrowser>> live;
    for (auto& [id, tab] : tabs_) { tab.closing = force || (id!=0 && id!=1);UpdateCacheView(tab); if(tab.browser && tab.closing) live.push_back(tab.browser); }
    for (auto& [id, browser] : popups_) live.push_back(browser);
    for (auto browser : live) browser->GetHost()->CloseBrowser(force);
    if(window_)FinalizeClosedTabs();
  }
  void EditPageScripts() {
    if (!options_.scripts.state) {
      Alert(@"当前资料的脚本设置无法读取。已停用书签和汉化，保留原文件。");
      return;
    }
    NSAlert* dialog = [[[NSAlert alloc] init] autorelease];
    dialog.messageText = @"书签与汉化";
    dialog.informativeText = @"仅更改当前资料。保存后将关闭所有窗口并重新启动，取消关闭会保留原设置。";
    auto view = [[[NSView alloc] initWithFrame:NSMakeRect(0, 0, 320, 64)] autorelease];
    auto check = [&](NSString* title, int y, bool enabled) {
      auto button = [NSButton checkboxWithTitle:title target:nil action:nil];
      button.frame = NSMakeRect(0, y, 320, 26);
      button.state = enabled ? NSControlStateValueOn : NSControlStateValueOff;
      [view addSubview:button];
      return button;
    };
    const auto current = options_.scripts.enabled;
    auto bookmarks = check(@"GBF 书签", 34, current.bookmarks);
    auto translation = check(@"GBF 汉化", 4, current.translation);
    dialog.accessoryView = view;
    [dialog addButtonWithTitle:@"保存并重启"];
    [dialog addButtonWithTitle:@"取消"];
    if ([dialog runModal] != NSAlertFirstButtonReturn || closing_) return;
    const gbrowser::PageFeatures next{bookmarks.state == NSControlStateValueOn,
                                      translation.state == NSControlStateValueOn};
    if (current == next) return;
    pending_scripts_ = next;
    CloseAll(false);
  }
  void CommandAction(int command) {
    game_keys_.Cancel();
    if (closing_) return;
    if(command==CloseTab)for(const auto& [id,window]:auxiliary_windows_){
      if(AuxiliaryNativeWindow(window.browser).isKeyWindow){window.browser->GetHost()->CloseBrowser(false);return;}
    }
    if(command==CloseTab && login_client_ && login_client_->browser() && AuxiliaryNativeWindow(login_client_->browser()).isKeyWindow){login_client_->browser()->GetHost()->CloseBrowser(false);return;}
    auto tab = Current(); auto browser = tab ? tab->browser : nullptr;
    if(command==Back || command==Forward || command==Reload || command==ReloadFresh || command==ZoomIn || command==ZoomOut || command==ZoomReset || command==Find || command==FindNext || command==FindPrevious) {
      auto found=tabs_.find(command_view_);
      if(dual_ && found!=tabs_.end() && found->second.secondary && !found->second.closing) browser=found->second.browser;
    }
    if(command>=400 && command<420){HelperCommand((command-400)/10,(command-400)%10);return;}
    if(command>=200 && command<264) {
      const size_t index=command-200;
      if(!proxy_ || !proxy_->menu() || proxy_->menu()->names!=proxy_names_ || index>=proxy_names_.size() || !proxy_->Select(proxy_names_[index]))
        Alert(@"代理操作尚未就绪或有操作正在执行，请稍后重新选择。");
      return;
    }
    switch (command) {
      case PageScripts: if (!helper_installing_) EditPageScripts(); break;
      case GameShortcuts: EditGameKeys(); break;
      case ModelControl: ToggleModel(); break;
      case CacheToggle: ToggleCache();break;
      case CacheInfo: {
        if(!cache_) {Alert(@"静态缓存不可用，浏览器仍可从网络加载资源。");break;}
        const auto stats=cache_->stats();
        Alert([NSString stringWithFormat:@"%@\n本次启动命中：%llu，写入：%llu，未命中：%llu\n文件：%llu，大小：%.2f MiB，错误：%llu\n上限 10 GiB；一周未命中会清理。只缓存服务器允许的公开静态资源。",
            stats.available?@"静态缓存可用":@"静态缓存尚未就绪或不可用",cache_->hits(),stats.writes,stats.misses,stats.files,
            static_cast<double>(stats.bytes)/(1024*1024),stats.errors]);break;
      }
      case CacheClear:
        if(cache_) cache_->Clear([self=CefRefPtr<Shell>(this)](bool success){if(!self->closing_ && !self->options_.smoke) Alert(success?@"静态缓存已清空。":@"静态缓存未能完整清空，请查看缓存状态。");});
        else Alert(@"静态缓存不可用。");
        break;
      case TarouHelper: ToggleHelper(0);break;
      case DisconnectTarou: DisconnectTarouSession();break;
      case ArcarumHelper: ToggleHelper(1);break;
      case DualGame: ToggleDual(); break;
      case CopyPrimary: CopyToSecondary(); break;
      case Downloads: OpenDownloads(); break;
      case HideLoading: ToggleLoadingDisplay(); break;
      case HideMoba: ToggleMoba(); break;
      case HideSecondaryMenu: UpdateSecondaryMenu(!hide_secondary_menu_,secondary_menu_width_,true); break;
      case SkillCooldown: ToggleCooldown(); break;
      case CaptureStop: capture_.Stop();for(const auto& [id,t]:tabs_) ConfigureCooldown(id);break;
      case CaptureClear: capture_.Clear();for(const auto& [id,t]:tabs_) ConfigureCooldown(id);break;
      case CaptureInfo:
        if(!capture_server_) Alert(@"本机抓取端点不可用，已有文件未被改动。");
        else Alert([NSString stringWithFormat:@"本机 MCP 使用 --capture-mcp --browser-pid %d 连接。\n限时抓取默认 120 秒，最长 600 秒。滚动抓取持续到停止，在内存限额内保留最近十分钟。停止后仍可读取，清空后释放记录。",getpid()]);
        break;
      case ProxyMenu:
        if(controller_crashed_ && tabs_.count(0) && tabs_.at(0).browser) {
          if(!tabs_.at(0).browser->IsLoading())tabs_.at(0).browser->GetMainFrame()->LoadURL(proxy_url_);
          if(!options_.smoke)Alert(@"代理控制页正在恢复，请稍后重新打开代理菜单。");
          break;
        }
        if(!proxy_ || !proxy_->ReadMenu()) Alert(@"ZeroOmega 控制页尚未就绪，请稍后再打开代理菜单。");
        break;
      case Back: case Forward: cef::PageHistory(browser, command == Forward); break;
      case Reload: case ReloadFresh: cef::ReloadPage(browser, command == ReloadFresh); break;
      case Address: address_->RequestFocus(); address_->SelectAll(false); break;
      case NewTab: AddTab(options_.home, false); break;
      case Releases: CheckPreviewUpdate(); break;
      case AutoPreview: ToggleAutoPreview(); break;
      case CloseTab: CloseTabId(selected_); break;
      case NextTab: case PreviousTab: {
        std::vector<int> ids; for (auto& [id,t] : tabs_) if(t.button && !t.closing) ids.push_back(id);
        auto found=std::find(ids.begin(), ids.end(), selected_);
        if (found != ids.end())
          Select(ids[starryfish::browser::CycleTab(static_cast<size_t>(found - ids.begin()), ids.size(), command == PreviousTab)]);
        break;
      }
      case ResumeDataCleanup: case CancelDataCleanup: {
        const bool cancel_preparation=command==CancelDataCleanup;
        if((options_.smoke
#ifdef STARRYFISH_SHELL_SMOKE
          && options_.cleanup_fixture<7
#endif
          ) || helper_installing_){Alert(@"请等待当前操作完成后再继续清理。");break;}
        std::vector<std::filesystem::path> remnants;
        std::set<std::filesystem::path> parents{options_.root->path().parent_path()};
        if(options_.cache_root)parents.insert(options_.cache_root->path().parent_path());
        for(const auto& path:parents){const auto found=FindCleanupRemnants(*PrivateDirectory::OpenOwned(path));remnants.insert(remnants.end(),found.begin(),found.end());}
        if(cancel_preparation)remnants.erase(std::remove_if(remnants.begin(),remnants.end(),[](const auto& path){return !IsCleanupRequest(path);}),remnants.end());
        if(remnants.empty()){Alert(@"没有找到可处理的清理记录。");break;}
        NSAlert* alert=[[[NSAlert alloc] init] autorelease];alert.messageText=cancel_preparation?@"撤销未开始的清理并退出？":@"继续未完成的清理并退出？";
        alert.informativeText=cancel_preparation?@"只移除所选任务中能够核验、且尚未隔离数据的准备记录，资料和缓存会保留。若已隔离数据、记录损坏或存在未知内容，会停止并保留。此操作会退出浏览器。":@"“资料与缓存”任务会继续清理原先确认的两处数据；若仍在使用原目录，其中数据也会被清除。隔离后新建的数据会保留。“残留目录”只处理该残留。请先备份需要的数据。无法核验的内容会保留并停止清理。此操作无法撤销。";
        NSPopUpButton* choices=[[[NSPopUpButton alloc] initWithFrame:NSMakeRect(0,0,600,28) pullsDown:NO] autorelease];
        for(const auto& path:remnants)[choices addItemWithTitle:[NSString stringWithFormat:@"%@：%s",IsCleanupRequest(path)?@"资料与缓存":@"残留目录",path.c_str()]];
        alert.accessoryView=choices;[alert addButtonWithTitle:@"取消"];[alert addButtonWithTitle:cancel_preparation?@"撤销准备记录并退出":@"继续清理并退出"];
#ifdef STARRYFISH_SHELL_SMOKE
        if(options_.cleanup_fixture>=7){
          const auto found=std::find(remnants.begin(),remnants.end(),options_.cleanup_retry_request);const bool bound=found!=remnants.end() && remnants.size()==1;
          if(bound)[choices selectItemAtIndex:std::distance(remnants.begin(),found)];
          std::cout<<"CLEANUP retry_candidate_bound="<<bound<<"\nCLEANUP retry_default_cancel="<<[alert.buttons.firstObject.title isEqualToString:@"取消"]<<"\nCLEANUP retry_scope_label="<<[choices.titleOfSelectedItem hasPrefix:@"资料与缓存："]<<std::endl;
          if(cancel_preparation)std::cout<<"CLEANUP metadata_only_label="<<([alert.informativeText containsString:@"资料和缓存会保留"] && [alert.buttons[1].title isEqualToString:@"撤销准备记录并退出"])<<std::endl;
          if(!bound)exit_code=1;const size_t button=bound && options_.cleanup_fixture!=8 && options_.cleanup_fixture!=12?1:0;
          dispatch_after(dispatch_time(DISPATCH_TIME_NOW,100*NSEC_PER_MSEC),dispatch_get_main_queue(),^{[alert.buttons[button] performClick:nil];});
        }
#endif
        if([alert runModal]==NSAlertSecondButtonReturn && choices.indexOfSelectedItem>=0){cleanup_remnant_=remnants.at(choices.indexOfSelectedItem);cleanup_cancellation_=cancel_preparation;switch_profile_.clear();helper_restart_=false;CloseAll(false);}
        break;
      }
      case CleanupData: {
        if((options_.smoke
#ifdef STARRYFISH_SHELL_SMOKE
            && !options_.cleanup_fixture
#endif
            ) || helper_installing_ || !options_.cache_root || !options_.components){Alert(@"当前无法安全清理应用数据。请等待助手安装完成，并确认资料和缓存目录可用。");break;}
        NSAlert* alert=[[[NSAlert alloc] init] autorelease];
        alert.messageText=@"清理本应用数据并退出？";
        alert.informativeText=[NSString stringWithFormat:@"将删除全部 %lu 份资料（包括登录状态和助手设置）、本应用设置、已安装助手和静态缓存。此操作无法撤销，请先备份需要的资料。\n\n资料：%s\n缓存：%s\n\n已下载的文件和应用程序将保留。",static_cast<unsigned long>(options_.profiles->profiles().size()),options_.root->path().c_str(),options_.cache_root->path().c_str()];
        [alert addButtonWithTitle:@"取消"];[alert addButtonWithTitle:@"清理并退出"];
#ifdef STARRYFISH_SHELL_SMOKE
        if(options_.cleanup_fixture){
          std::cout<<"CLEANUP confirmation_default_cancel="<<[alert.buttons.firstObject.title isEqualToString:@"取消"]<<std::endl;
          const size_t button=options_.cleanup_fixture==3?0:1;
          dispatch_after(dispatch_time(DISPATCH_TIME_NOW,100*NSEC_PER_MSEC),dispatch_get_main_queue(),^{[alert.buttons[button] performClick:nil];});
        }
#endif
        if([alert runModal]==NSAlertSecondButtonReturn){cleanup_on_close_=true;switch_profile_.clear();helper_restart_=false;CloseAll(false);}
        break;
      }
      case Quit: CloseAll(false); break;
      case ProxySettings: AddTab(proxy_url_, false, true); break;
      case ExportSettings: case ImportSettings: MigrateProfile(command == ImportSettings); break;
      case Profiles: ManageProfiles(); break;
      case InstallHelpers: InstallLocalHelpers();break;
      case DownloadHelpers: InstallLatestHelpers(false);break;
      case UpdateTarou: InstallLatestHelpers(true);break;
      case RestoreHelpers: RestorePreviousHelpers();break;
      case Theme: dark_=!dark_; ApplyTheme(); SaveSettings(); break;
      case Layout: alternate_=!alternate_; ConfigureLayout(); SaveSettings(); break;
      case ZoomIn: case ZoomOut: case ZoomReset: ZoomView(browser,command);break;
      case Find: case FindNext: case FindPrevious: {
        if (!browser || options_.smoke) break;
        auto query = search_.query();
        if (command == Find || query.empty()) {
          NSAlert* alert = [[[NSAlert alloc] init] autorelease];
          alert.messageText = @"在页面中查找";
          auto text = [[[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 320, 24)] autorelease];
          text.stringValue = [NSString stringWithUTF8String:query.c_str()];
          alert.accessoryView = text;
          alert.window.initialFirstResponder = text;
          [alert addButtonWithTitle:@"查找"];
          [alert addButtonWithTitle:@"取消"];
          if ([alert runModal] != NSAlertFirstButtonReturn || closing_ || !browser->IsValid()) break;
          query = [text.stringValue UTF8String];
          search_.End(browser->GetIdentifier());
          if (query.empty()) { browser->GetHost()->StopFinding(true); break; }
        }
        cef::FindTextInPage(browser, search_, query, command != FindPrevious);
        break;
      }
    }
  }
  void RendererTerminated(int id) {
    const auto found=tabs_.find(id);if(closing_ || found==tabs_.end() || found->second.closing)return;
#ifdef STARRYFISH_SHELL_SMOKE
    ++helper_render_terminations_[id];
#endif
    // A crashed renderer may leave its last URL/frame in the browser object.
    // Revoke document-bound state even for secondary and controller views.
    if(id==1 || IsHelper(id)){DocumentFailed(id,ERR_FAILED);return;}
    Navigation(id);
    if(id==0){controller_crashed_=true;RevokeAuxiliary();}
  }
  void DocumentFailed(int id,int code) {
    if(id==1 && (code!=ERR_ABORTED || !primary_document_ready_)){primary_document_ready_=false;primary_document_failed_=true;}
    if(id==1 && code!=ERR_ABORTED && !closing_){RevokeAuxiliary();Navigation(id);for(int i=0;i<2;++i){helpers_[i].failed=helpers_[i].visible;HelperStatus(i);}return;}
    if(IsHelper(id) && code!=ERR_ABORTED && !closing_){Navigation(id);const int index=HelperIndex(id);auto& pane=helpers_[index];pane.failed=true;pane.ready=false;if(index==0)tarou_binding_.PageFailed(id);HelperStatus(index);return;}
    // Chrome can reject the first extension navigation before unpacked
    // registration finishes. Retry only loading that document, before any action.
    if(id!=0 || code!=ERR_BLOCKED_BY_CLIENT || closing_ || !proxy_ || proxy_->started() || ++controller_load_attempts_>20) return;
    CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self) {
      if(self->closing_ || !self->proxy_ || self->proxy_->started()) return;
      const auto found=self->tabs_.find(0);
      if(found!=self->tabs_.end() && found->second.browser) found->second.browser->GetMainFrame()->LoadURL(self->proxy_url_);
    },CefRefPtr<Shell>(this)),250);
  }
  void DocumentStarted(int id) {
    if(id==1){primary_document_ready_=false;primary_document_failed_=false;}
  }
  void DocumentLoaded(int id,int status) {
    if(id==1)primary_document_ready_=!primary_document_failed_ && status>=200 && status<300;
    const auto found=tabs_.find(id);if(found!=tabs_.end()) ++found->second.completed_loads;
    if(found!=tabs_.end() && ZoomSurface(found->second)){found->second.zoom_pending=true;ConfigureViewZoom();}
    if(id==0 && !closing_ && proxy_) proxy_->DocumentReady();
    if(id==1){RequestHelperTarget();EnsureSecondary();}
    if(found!=tabs_.end() && found->second.helper>=0){BindHelper(found->second.helper);HelperStatus(found->second.helper);return;}
    ApplyDisplay(id);
    if(found!=tabs_.end() && !found->second.controller && found->second.browser && !found->second.game_ui) {
      found->second.game_ui=new GameUi(found->second.browser,[this,id](GameUi::Geometry geometry){GameGeometry(id,geometry);});
    }
  }
  bool GameRoute(const std::string& url) const {
#ifdef STARRYFISH_SHELL_SMOKE
    if(options_.smoke && url.rfind(options_.home+"#",0)==0) return true;
    if(options_.dual_fixture && url==options_.home+"/recovered#restart")return true;
#endif
    return gbrowser::CopyableGameRoute<char>(url);
  }
  void Input(int id) {
    const auto found=tabs_.find(id);
    if(found==tabs_.end() || found->second.closing || (id!=selected_ && !(dual_ && found->second.secondary)) || !found->second.browser) return;
    if (command_view_ != id) { command_view_ = id; UpdateChrome(); }
    if(GameRoute(found->second.browser->GetMainFrame()->GetURL())) {pointer_game_=id;RefreshCooldown();}
  }
  void PointerInput(int x,int y) {
    for(bool secondary:{false,true}) {
      const auto area=GameBounds(secondary);
      if(x>=area.x && x<area.x+area.width && y>=area.y && y<area.y+area.height) Input(secondary?secondary_id_:selected_);
    }
  }
  std::shared_ptr<cache::Service> Cache() const {return cache_;}
  std::shared_ptr<cache::View> CacheView(int id,bool popup) const {
    const auto found=tabs_.find(id);return popup || found==tabs_.end()?nullptr:found->second.cache_view;
  }
  void Navigation(int id) {
    if (model_ && (id == 1 || id == helpers_[0].id)) StopModel();
    CancelGameKeys(id);
    if(id==login_intent_.tab){CancelLoginProbe();if(login_client_)login_client_->SourceNavigation();}
    if(id==0 && zoom_document_)zoom_document_->Navigation();
    const auto zoom=tabs_.find(id);if(zoom!=tabs_.end()){
      auto& tab=zoom->second;
      if (tab.browser) search_.End(tab.browser->GetIdentifier());
      if(tab.zoom_ready && tab.browser)tab.zoom_desired=tab.browser->GetHost()->GetZoomLevel();
      tab.zoom_ready=false;tab.zoom_pending=true;
    }
    if(id==0 || id==1){
      ++target_serial_;target_query_=false;target_valid_=false;target_attempted_=false;
      if(target_document_)target_document_->Navigation();
      for(int i=0;i<2;++i){auto& pane=helpers_[i];if(pane.document && pane.document->busy()){pane.failed=true;pane.document->Navigation();}pane.ready=false;HelperStatus(i);}
    }
    const int helper=HelperIndex(id);if(helper>=0){RevokeAuxiliary(helper);auto& pane=helpers_[helper];if(pane.document)pane.document->Navigation();if(pane.identity_query)pane.identity_query->Cancel();pane.identity_query=nullptr;pane.identity.reset();pane.ready=false;}
    if(id==0 && proxy_) proxy_->Navigation();
    const auto found=tabs_.find(id);if(found!=tabs_.end()) {++found->second.navigation_epoch;++found->second.cache_view->epoch;found->second.cache_view->allowed=false;if(found->second.game_ui) found->second.game_ui->Reset();if(found->second.cooldown) found->second.cooldown->Reset();}
  }
#ifdef STARRYFISH_SHELL_SMOKE
  void DualResult(const std::string& name,bool passed){std::cout<<"DUAL "<<name<<"="<<passed<<std::endl;if(!passed)exit_code=1;}
  bool CleanupLeaveFixture()const{return options_.cleanup_fixture==4 || options_.cleanup_fixture==5 || options_.cleanup_fixture==9 || options_.cleanup_fixture==13;}
  void FixtureLeaveAlert(NSAlert* alert){
    if(CleanupLeaveFixture()){if(options_.cleanup_fixture==9 || options_.cleanup_fixture==13)std::cout<<"CLEANUP retry_intent_armed="<<(cleanup_remnant_==options_.cleanup_retry_request && cleanup_cancellation_==(options_.cleanup_fixture==13))<<std::endl;dispatch_after(dispatch_time(DISPATCH_TIME_NOW,100*NSEC_PER_MSEC),dispatch_get_main_queue(),^{[alert.buttons[1] performClick:nil];});}
  }
  void FixtureLeaveResult(bool accepted){if(CleanupLeaveFixture()){cleanup_stayed_=!accepted;std::cout<<"CLEANUP beforeunload_cancelled="<<!accepted<<std::endl;}}
  void CleanupSmoke(int stage,int attempts){
    const auto tab=tabs_.find(1);
    const bool ready=tab!=tabs_.end() && tab->second.browser && tab->second.completed_loads && !tab->second.browser->IsLoading() && cache_ && cache_->stats().initialized && cache_->stats().available && (!CleanupLeaveFixture() || stage>=4 || (proxy_ && proxy_->ready() && !proxy_->busy() && (stage!=0 || !cleanup_proxy_seeded_ || proxy_->verified())));
    const bool wait=(stage==1 && (!smoke_display_checks_.count("cleanup_storage") || (options_.cleanup_fixture==5 && (!tabs_.count(cleanup_unload_id_) || !tabs_.at(cleanup_unload_id_).browser || !tabs_.at(cleanup_unload_id_).completed_loads || tabs_.at(cleanup_unload_id_).browser->IsLoading())))) ||
      (stage==2 && (!smoke_display_checks_.count("cleanup_unload_installed") || !smoke_input_ || !smoke_input_->complete())) ||
      (stage==3 && !smoke_display_checks_.count("cleanup_activation")) || (stage==4 && !cleanup_stayed_) ||
      (stage==5 && ((options_.cleanup_fixture==5 && !smoke_display_checks_.count("cleanup_other_ready")) || !smoke_display_checks_.count("cleanup_after_stay") || (tabs_.count(0) && proxy_ && !proxy_->ready()))) ||
      (stage==6 && proxy_ && (proxy_->menu_loading() || !proxy_->menu()));
    if(stage==4 && cleanup_stayed_ && !ready){std::cout<<"CLEANUP main_retained=0"<<std::endl;exit_code=1;CloseAll(true);return;}
    if(!ready || wait){
      if(attempts>=100){std::cout<<"CLEANUP ready=0"<<std::endl;exit_code=1;CloseAll(true);return;}
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,int s,int a){self->CleanupSmoke(s,a);},CefRefPtr<Shell>(this),stage,attempts+1),100);return;
    }
    if(!stage && CleanupLeaveFixture() && !cleanup_proxy_seeded_){
      cleanup_proxy_seeded_=true;if(!proxy_->Select("direct")){exit_code=1;CloseAll(true);return;}
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->CleanupSmoke(0,0);},CefRefPtr<Shell>(this)),100);return;
    }
    if(!stage){
      if(options_.cleanup_fixture==5){AddTab(options_.home+"#other",false);cleanup_unload_id_=next_id_;}
      ProbeDisplay(1,"cleanup_storage",options_.cleanup_fixture>=7?"(()=>{localStorage.setItem('cleanup-synthetic','new-browser-data');document.cookie='cleanup_synthetic=2;path=/';return localStorage.getItem('cleanup-synthetic')==='new-browser-data' && document.cookie.includes('cleanup_synthetic=2')})()":"(()=>{localStorage.setItem('cleanup-synthetic','retained-until-cleanup');document.cookie='cleanup_synthetic=1;path=/';return localStorage.getItem('cleanup-synthetic')==='retained-until-cleanup' && document.cookie.includes('cleanup_synthetic=1')})()");
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->CleanupSmoke(1,0);},CefRefPtr<Shell>(this)),100);return;
    }
    if(stage==1 && CleanupLeaveFixture()){
      ProbeDisplay(cleanup_unload_id_,"cleanup_unload_installed","(()=>{window.onbeforeunload=()=>'';return typeof window.onbeforeunload==='function'})()");
      smoke_input_=new FixtureInput;smoke_input_->Send(tabs_.at(cleanup_unload_id_).browser,"left");
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->CleanupSmoke(2,0);},CefRefPtr<Shell>(this)),100);return;
    }
    if(stage==2){ProbeDisplay(cleanup_unload_id_,"cleanup_activation","navigator.userActivation.hasBeenActive");CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->CleanupSmoke(3,0);},CefRefPtr<Shell>(this)),100);return;}
    if(stage==4){
      const bool cancelled=!closing_ && !cleanup_on_close_ && !cleanup_requested && cleanup_remnant_.empty() && cleanup_remnant_requested.empty() && !cleanup_cancellation_ && !cleanup_cancellation_requested;
      std::cout<<"CLEANUP cleanup_intent_cancelled="<<cancelled<<std::endl;if(!cancelled)exit_code=1;
      if(options_.cleanup_fixture==5)ProbeDisplay(cleanup_unload_id_,"cleanup_other_ready","(()=>{window.onbeforeunload=null;return localStorage.getItem('cleanup-synthetic')==='retained-until-cleanup'})()");
      ProbeDisplay(1,"cleanup_after_stay",options_.cleanup_fixture==9 || options_.cleanup_fixture==13?"(()=>{window.onbeforeunload=null;return localStorage.getItem('cleanup-synthetic')==='new-browser-data' && document.cookie.includes('cleanup_synthetic=2')})()":"(()=>{window.onbeforeunload=null;return localStorage.getItem('cleanup-synthetic')==='retained-until-cleanup' && document.cookie.includes('cleanup_synthetic=1')})()");
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->CleanupSmoke(5,0);},CefRefPtr<Shell>(this)),100);return;
    }
    if(stage==5){
      const bool retained=tabs_.count(0) && tabs_.at(0).browser && proxy_ && proxy_->ready() && tabs_.at(0).browser->GetIdentifier()==cleanup_proxy_id_ && tab->second.browser->GetIdentifier()==cleanup_primary_id_;
      std::cout<<"CLEANUP main_retained="<<(tab->second.browser->GetIdentifier()==cleanup_primary_id_)<<"\nCLEANUP controller_retained="<<retained<<"\nCLEANUP cleanup_after_stay="<<smoke_display_checks_["cleanup_after_stay"]<<std::endl;
      if(options_.cleanup_fixture==5)std::cout<<"CLEANUP other_page_resumed="<<smoke_display_checks_["cleanup_other_ready"]<<std::endl;
      if(!retained || !smoke_display_checks_["cleanup_after_stay"] || (options_.cleanup_fixture==5 && !smoke_display_checks_["cleanup_other_ready"])){exit_code=1;CloseAll(false);return;}
      CommandAction(ProxyMenu);
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->CleanupSmoke(6,0);},CefRefPtr<Shell>(this)),100);return;
    }
    if(stage==6){
      const bool menu=proxy_ && proxy_->menu() && !proxy_->menu()->names.empty();
      const bool no_replay=proxy_ && !proxy_->verified() && proxy_reloads_==cleanup_proxy_reloads_ && options_.profiles->OpenProfile(options_.profiles->selected())->Read("proxy-choice.state")==cleanup_proxy_record_;
      std::cout<<"CLEANUP proxy_menu_restored="<<menu<<"\nCLEANUP proxy_not_replayed="<<no_replay<<std::endl;if(!menu || !no_replay)exit_code=1;
      CefPostTask(TID_IO,base::BindOnce([](CefRefPtr<Shell> self,std::shared_ptr<cache::Service> cache){
        const bool accepted=cache->Lookup("https://prd-game-a-granbluefantasy.akamaized.net/assets_en/img/cleanup-0.png",[self](std::optional<gbrowser::cache::Entry> entry){const bool alive=entry && entry->body==std::string(4096,'s');CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,bool alive){std::cout<<"CLEANUP cache_worker_alive="<<alive<<std::endl;if(!alive)exit_code=1;self->CloseAll(false);},self,alive));});
        if(!accepted)CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){std::cout<<"CLEANUP cache_worker_alive=0"<<std::endl;exit_code=1;self->CloseAll(false);},self));
      },CefRefPtr<Shell>(this),cache_));return;
    }
    if(stage==3 && (!smoke_input_->success() || !smoke_display_checks_["cleanup_unload_installed"] || !smoke_display_checks_["cleanup_activation"])){
      std::cout<<"CLEANUP activation=0"<<std::endl;exit_code=1;CloseAll(true);return;
    }
    if(!smoke_display_checks_["cleanup_storage"]){std::cout<<"CLEANUP storage=0"<<std::endl;exit_code=1;CloseAll(true);return;}
    std::cout<<"CLEANUP storage=1"<<std::endl;if(options_.cleanup_fixture>=7)std::cout<<"CLEANUP new_browser_storage=1"<<std::endl;
    if(options_.cleanup_fixture==2)options_.root->CreateFile("foreign-note","synthetic retained file\n");
    CefPostTask(TID_IO,base::BindOnce([](CefRefPtr<Shell> self,std::shared_ptr<cache::Service> cache){
      for(int i=0;i<8;++i){gbrowser::cache::Entry e;e.url="https://prd-game-a-granbluefantasy.akamaized.net/assets_en/img/cleanup-"+std::to_string(i)+".png";e.body=std::string(4096,'s');e.expected_length=e.body.size();e.stored=cache::Now();e.expires=e.stored+3600;cache->Store(std::move(e));}
      CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){
        if(self->CleanupLeaveFixture()){self->cleanup_proxy_id_=self->tabs_.at(0).browser->GetIdentifier();self->cleanup_primary_id_=self->tabs_.at(1).browser->GetIdentifier();self->cleanup_proxy_reloads_=self->proxy_reloads_;self->cleanup_proxy_record_=self->options_.profiles->OpenProfile(self->options_.profiles->selected())->Read("proxy-choice.state");}
        self->CommandAction(self->options_.cleanup_fixture>=11?CancelDataCleanup:self->options_.cleanup_fixture>=7 && self->options_.cleanup_fixture<=9?ResumeDataCleanup:CleanupData);
        if(self->CleanupLeaveFixture())CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->CleanupSmoke(4,0);},self),100);
        if(self->options_.cleanup_fixture==8 || self->options_.cleanup_fixture==12){const bool cancelled=!self->closing_ && self->cleanup_remnant_.empty() && cleanup_remnant_requested.empty() && !self->cleanup_cancellation_ && !cleanup_cancellation_requested;std::cout<<"CLEANUP retry_cancelled="<<cancelled<<std::endl;if(!cancelled)exit_code=1;self->CloseAll(false);}
        if(self->options_.cleanup_fixture==3){const bool cancelled=!self->closing_ && !self->cleanup_on_close_ && !cleanup_requested;std::cout<<"CLEANUP confirmation_cancelled="<<cancelled<<std::endl;if(!cancelled)exit_code=1;self->CloseAll(false);}
      },self));
    },CefRefPtr<Shell>(this),cache_));
  }
  void DualRestoreSmoke(int stage,int attempt){
    if(closing_ || !options_.dual_fixture)return;
    if(helper_evaluation_ && helper_evaluation_->complete()){
      const bool passed=helper_evaluation_->success();helper_evaluation_=nullptr;
      smoke_display_checks_[helper_evaluation_key_]=passed;DualResult(helper_evaluation_key_,passed);
    }
    const auto main=tabs_.find(1),side=tabs_.find(secondary_id_);
    const auto loaded=[](const auto& item){return item.browser && item.completed_loads && !item.browser->IsLoading() && !item.closing;};
    bool wait=main==tabs_.end() || !loaded(main->second) || !proxy_ || !proxy_->ready() || proxy_->busy();
    if(stage==2)wait=wait || side==tabs_.end() || !loaded(side->second);
    if(stage==3 || stage==4)wait=wait || !smoke_display_checks_.count(stage==3?"primary_storage":"shared_profile");
    if(wait){
      if(attempt>=150){DualResult("ready",false);CloseAll(true);return;}
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,int s,int a){self->DualRestoreSmoke(s,a);},CefRefPtr<Shell>(this),stage,attempt+1),100);return;
    }
    if(exit_code){CloseAll(true);return;}
    if(stage==0){
      const bool fresh=options_.dual_fixture==1;
      DualResult("saved_mode",dual_!=fresh && (fresh?game_width_==0 && secondary_id_==0:game_width_>=160));
      if(fresh){
        const auto work=window_->GetDisplay()->GetWorkArea();
        window_->SetBounds(CefRect(work.x+8,work.y+40,640,std::min(700,work.height-40)));
        ToggleDual();stage=2;
      }else stage=options_.dual_fixture>=3?1:2;
    }else if(stage==1){
      DualResult("deferred",dual_ && secondary_pending_ && !secondary_id_ && dual_created_==0 && tabs_.size()==2);
      main->second.browser->GetMainFrame()->LoadURL(options_.dual_fixture==4?options_.home+"/recovered#restart":options_.home+"#restart");stage=2;
    }else if(stage==2){
      const auto right=GameBounds(false),left=GameBounds(true);const int before=secondary_id_;
      if(options_.dual_fixture==1) {
        const auto work=window_->GetDisplay()->GetWorkArea(),outer=window_->GetBoundsInScreen();
        DualResult("left_edge_expand",outer.x==work.x && outer.width==640+left.width+6 &&
                   outer.x+outer.width<=work.x+work.width && side->second.window->GetBoundsInScreen()==left &&
                   main->second.window->GetBoundsInScreen()==right);
      }
      EnsureSecondary();EnsureSecondary();
      DualResult("one_restored_view",dual_ && !secondary_pending_ && dual_created_==1 && !dual_created_early_ &&
        secondary_id_==before && tabs_.size()==3 && main->second.browser!=side->second.browser &&
        side->second.browser->GetMainFrame()->GetURL()==main->second.browser->GetMainFrame()->GetURL());
      DualResult("layout",left.width>0 && right.width==game_width_ && left.x+left.width+6==right.x && left.height==right.height &&
        side->second.window->IsVisible() && main->second.window->IsVisible());
      DualResult("context",main->second.browser->GetHost()->GetRequestContext()->IsSame(side->second.browser->GetHost()->GetRequestContext()));
      HelperBrowserCheck(main->second.browser,"primary_storage",options_.dual_fixture==1?
        "if(localStorage.getItem('__starryfishDualRestore')!==null)return false;localStorage.setItem('__starryfishDualRestore','synthetic-retained');return true;":
        "return localStorage.getItem('__starryfishDualRestore')==='synthetic-retained';");stage=3;
    }else if(stage==3){
      HelperBrowserCheck(side->second.browser,"shared_profile","return localStorage.getItem('__starryfishDualRestore')==='synthetic-retained';");stage=4;
    }else {CloseAll(true);return;}
    CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,int next){self->DualRestoreSmoke(next,0);},CefRefPtr<Shell>(this),stage),250);
  }
  void HelperQueryTarget(int,int) {
    smoke_display_checks_.erase("helper_target_retained");
    if(target_query_)return;
    target_attempted_=false;RequestHelperTarget();
  }
  void HelperBrowserCheck(CefRefPtr<CefBrowser> browser,const std::string& key,const std::string& body){
    helper_evaluation_key_=key;helper_evaluation_=new FixtureEvaluation;
    helper_evaluation_->Send(browser,"(async()=>{"+body+"})()");
  }
  void HelperCheck(int id,const std::string& key,const std::string& body){HelperBrowserCheck(tabs_.at(id).browser,key,body);}
  void HelperWindowResult(const std::string& key,bool success){std::cout<<"SHELL "<<key<<"="<<success<<std::endl;if(!success)exit_code=1;}
  void LoginResult(const std::string& key,bool success){std::cout<<"LOGIN "<<key<<"="<<success<<std::endl;if(!success)exit_code=1;}
  void LoginClick(){smoke_input_=new FixtureInput;smoke_input_->Send(tabs_.at(1).browser,"left");}
  void LoginSmoke(int stage,int attempts){
    if(closing_ || !options_.login_fixture)return;
    if(helper_evaluation_ && helper_evaluation_->complete()){
      const bool success=helper_evaluation_->success();helper_evaluation_=nullptr;smoke_display_checks_[helper_evaluation_key_]=success;LoginResult(helper_evaluation_key_,success);
    }
    const auto main=tabs_.find(1);const bool ready=main!=tabs_.end() && main->second.browser && main->second.completed_loads && !main->second.browser->IsLoading();
    bool wait=!ready;
    if(stage==0)wait=wait || !proxy_ || !proxy_->ready() || proxy_->busy();
    const char* key=stage==1?"login_document":stage==3?"login_opener":stage==4?"login_hidden_setup":stage==7?"login_navigation_setup":stage==12?"login_retry_setup":stage==16?"login_bad_intent_setup":stage==20?"login_form_resources":nullptr;
    if(key)wait=wait || !smoke_display_checks_.count(key);
    if(stage==2)wait=wait || smoke_login_created_<1 || smoke_login_closed_<1 || smoke_login_reloads_<1 || main->second.completed_loads<=smoke_login_loads_;
    if(stage==5)wait=wait || smoke_login_closed_<2 || smoke_login_probe_results_<2;
    if(stage==8)wait=wait || smoke_login_created_<3 || !login_client_ || !login_client_->browser();
    if(stage==9)wait=wait || smoke_login_closed_<3 || main->second.browser->GetMainFrame()->GetURL()!="https://game.granbluefantasy.jp/#raid_multi/synthetic-login";
    if(stage==11)wait=wait || main->second.browser->GetMainFrame()->GetURL()!=kLoginFixtureEntry;
    if(stage==13)wait=wait || smoke_login_closed_<4 || login_client_;
    if(stage==14)wait=wait || smoke_login_closed_<5 || smoke_login_reloads_<2 || main->second.completed_loads<=smoke_login_loads_;
    if(stage==17)wait=wait || smoke_login_created_<6 || !login_client_ || !login_client_->browser() || login_fixture_federated.load()<6;
    if(stage==19)wait=wait || smoke_login_closed_<6 || smoke_login_probe_results_<4;
    if(wait){
      if(attempts>=100){std::cout<<"LOGIN diagnostic_timeout="<<stage<<","<<smoke_login_created_<<","<<smoke_login_closed_<<","<<smoke_login_reloads_<<","<<smoke_login_probe_results_<<","<<login_attempt_<<","<<(smoke_input_ && smoke_input_->complete())<<","<<(smoke_input_ && smoke_input_->success())<<std::endl;exit_code=1;CloseAll(true);return;}
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,int stage,int attempts){self->LoginSmoke(stage,attempts);},CefRefPtr<Shell>(this),stage,attempts+1),100);return;
    }
    if(exit_code){CloseAll(true);return;}
    if(stage==0){HelperCheck(1,"login_document","const b=document.querySelector('#login-button'),h=document.elementFromPoint(140,120);return location.href==='https://game.granbluefantasy.jp/#login' && b && typeof b.onclick==='function' && (b===h || b.contains(h));");}
    else if(stage==1){smoke_login_loads_=main->second.completed_loads;LoginClick();}
    else if(stage==2){
      LoginResult("login_source_context",smoke_login_native_proof_);
      LoginResult("login_bridge",login_fixture_starts==1 && login_fixture_federated==1 && login_fixture_bridges==1 && login_fixture_callbacks==1);
      LoginResult("login_grace",smoke_login_grace_);
      HelperCheck(1,"login_opener","return window.__sfSyntheticLoginOpener===true;");
    }else if(stage==3){
      LoginResult("login_single_reload",smoke_login_reloads_==1 && smoke_login_probe_results_==1);
      smoke_login_loads_=main->second.completed_loads;HelperCheck(1,"login_hidden_setup","document.querySelector('#channel').style.display='none';return true;");
    }else if(stage==4)LoginClick();
    else if(stage==5){
      LoginResult("login_hidden_no_reload",smoke_login_reloads_==1 && main->second.completed_loads==smoke_login_loads_);
      CefRefPtr<CefClient> client;const auto browser=main->second.browser;const auto frame=browser->GetMainFrame();
      LoginResult("login_admission_scope",!PrepareLogin(1,99,browser,frame,gbrowser::checks::kLoginFixtureStart,false,client) &&
          !PrepareLogin(1,99,browser,frame,"https://invalid.test/",true,client) &&
          !PrepareLogin(0,99,tabs_.at(0).browser,tabs_.at(0).browser->GetMainFrame(),gbrowser::checks::kLoginFixtureStart,true,client));
    }else if(stage==6){HelperCheck(1,"login_navigation_setup","document.querySelector('#channel').style.display='block';return true;");}
    else if(stage==7){login_fixture_close_delay=700;LoginClick();}
    else if(stage==8){main->second.browser->GetMainFrame()->LoadURL("https://game.granbluefantasy.jp/#raid_multi/synthetic-login");}
    else if(stage==9){
      smoke_login_loads_=main->second.completed_loads;
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->LoginSmoke(10,0);},CefRefPtr<Shell>(this)),1000);return;
    }else if(stage==10){
      LoginResult("login_navigation_cancel",smoke_login_reloads_==1 && smoke_login_probe_results_==2 && main->second.completed_loads==smoke_login_loads_);
      main->second.browser->GetMainFrame()->LoadURL(kLoginFixtureEntry);
    }else if(stage==11){HelperCheck(1,"login_retry_setup","document.querySelector('#channel').style.display='block';return true;");}
    else if(stage==12){login_fixture_close_delay=200;LoginClick();}
    else if(stage==13){smoke_login_loads_=main->second.completed_loads;LoginClick();}
    else if(stage==14){LoginResult("login_new_intent_cancel",smoke_login_reloads_==2 && smoke_login_probe_results_==3 && smoke_login_native_proof_);}
    else if(stage==15){HelperCheck(1,"login_bad_intent_setup","window.__sfLoginTarget='https://connect.mobage.jp/federated/login/mobage';document.querySelector('#channel').style.display='none';return true;");}
    else if(stage==16){smoke_login_bridge_before_=login_fixture_bridges;LoginClick();}
    else if(stage==17){CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->LoginSmoke(18,0);},CefRefPtr<Shell>(this)),400);return;}
    else if(stage==18){
      LoginResult("login_bridge_requires_intent",login_fixture_bridges==smoke_login_bridge_before_ && login_client_ && login_client_->browser() && login_client_->browser()->GetMainFrame()->GetURL()!=gbrowser::checks::kLoginFixtureBridge);
      if(login_client_ && login_client_->browser())login_client_->browser()->GetHost()->CloseBrowser(true);
    }else if(stage==19){
      LoginResult("login_no_replay",smoke_login_reloads_==2 && smoke_login_probe_results_==4 && !login_client_);
      HelperCheck(1,"login_form_resources","return ['style','image','script','widget'].every(key=>sessionStorage.getItem('login-resource-'+key)==='true');");
    }else if(stage==20){CloseAll(true);return;}
    else{CloseAll(true);return;}
    CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,int stage){self->LoginSmoke(stage,0);},CefRefPtr<Shell>(this),stage+1),100);
  }
  void HelperSmoke(int stage,int attempts) {
    if(closing_ || !options_.helper_fixture) return;
    if(helper_evaluation_ && helper_evaluation_->complete()) {
      const bool success=helper_evaluation_->success();helper_evaluation_=nullptr;
      smoke_display_checks_[helper_evaluation_key_]=success;std::cout<<"SHELL "<<helper_evaluation_key_<<"="<<success<<std::endl;if(!success) exit_code=1;
    }
    const auto ready=[this](int id){const auto found=tabs_.find(id);return found!=tabs_.end() && found->second.browser && found->second.completed_loads && !found->second.closing;};
    if(stage==0 && ready(1) && proxy_ && proxy_->ready() && !proxy_->busy() && !helper_proxy_selected_) {
      helper_proxy_selected_=true;
      if(!(proxy_->verified() && proxy_->preference().custom_name=="direct") && !proxy_->Select("direct")) {exit_code=1;CloseAll(true);return;}
    }
    bool wait=false;
    if(stage==0) wait=!ready(1) || !proxy_ || !proxy_->ready() || proxy_->busy() || !proxy_->verified();
    if(stage==1) wait=!helper_target_ || !target_valid_ || target_query_;
    if(stage==2) wait=!ready(helper_tarou_) || (options_.helper_failure_fixture?!helpers_[0].failed:!helpers_[0].ready);
    if(stage==3) wait=!smoke_display_checks_.count(options_.helper_failure_fixture?"helper_runtime_failure":"helper_tarou");
    if(stage==4) wait=!ready(helper_arcarum_) || !helpers_[1].ready;
    if(stage==5) wait=!smoke_display_checks_.count("helper_arcarum");
    if(stage==6) wait=!ready(secondary_id_);
    if(stage==7) wait=!smoke_display_checks_.count("helper_target_retained");
    if(stage==8) wait=!ready(1) || tabs_.at(1).browser->GetMainFrame()->GetURL()!=kCooldownMainUrl || !tabs_.at(1).cooldown || !tabs_.at(1).cooldown->ready();
    if(stage==9) wait=!smoke_display_checks_.count("helper_host_target_attached");
    if(stage==10) wait=!smoke_display_checks_.count("helper_debugger");
    if(stage==65) wait=!smoke_display_checks_.count("helper_debugger_viewports");
    if(stage==66) wait=helpers_[0].document && helpers_[0].document->busy();
    if(stage==11) wait=!smoke_display_checks_.count("helper_network_event") || !tabs_.at(1).cooldown || !tabs_.at(1).cooldown->completions() || CaptureFixtureBodies()<1;
    if(stage==12) wait=!smoke_display_checks_.count("helper_debugger_detached");
    if(stage==13) wait=!tabs_.at(1).cooldown || tabs_.at(1).cooldown->completions()<=helper_cd_before_ || CaptureFixtureBodies()<=helper_capture_before_;
    if(stage==14) wait=!smoke_display_checks_.count("helper_storage_tarou");
    if(stage==15) wait=!smoke_display_checks_.count("helper_storage_arcarum");
    if(stage==16) wait=!smoke_display_checks_.count("helper_panel_token");
    if(stage==17) wait=secondary_id_!=0;
    if(stage==18) wait=!smoke_display_checks_.count("helper_panel_document");
    if(stage==19) wait=tabs_.count(helper_retired_) || helpers_[0].id==helper_retired_ || !helpers_[0].ready;
    if(stage==20) wait=!smoke_display_checks_.count("helper_retry_document");
    if(stage==21){
      const auto loaded=std::find_if(auxiliary_windows_.begin(),auxiliary_windows_.end(),[](const auto& item){return item.second.loaded;});
      wait=!smoke_display_checks_.count("helper_window_api") || loaded==auxiliary_windows_.end();
    }
    if(stage==22)wait=!smoke_display_checks_.count("helper_window_document") || (helper_window_export_started_ && !smoke_download_blob_complete_);
    const char* denied_key=stage==23?"helper_window_nested_api":stage==24?"helper_window_foreign_api":stage==25?"helper_window_unknown_api":stage==26?"helper_window_noopener_api":stage==29?"helper_window_fifth_api":nullptr;
    if(denied_key)wait=!smoke_display_checks_.count(denied_key) || helper_aux_created_!=helper_aux_created_before_+1 || helper_aux_closed_!=helper_aux_closed_before_+1;
    if(stage==27 || stage==32 || stage==35)wait=!auxiliary_windows_.empty();
    if(stage==28 || stage==31){
      const char* key=stage==28?"helper_window_four_api":"helper_window_replace_api";
      wait=!smoke_display_checks_.count(key) || auxiliary_windows_.size()!=4 || std::any_of(auxiliary_windows_.begin(),auxiliary_windows_.end(),[](const auto& item){return !item.second.loaded;});
    }
    if(stage==30)wait=auxiliary_windows_.size()!=3 || auxiliary_windows_.count(helper_aux_browser_);
    if(stage==36){
      const auto found=auxiliary_windows_.find(helper_aux_browser_);
      auto native=found==auxiliary_windows_.end()?nil:AuxiliaryNativeWindow(found->second.browser);
      wait=!native || !native.isKeyWindow;
      if(native && wait)[native makeKeyAndOrderFront:nil];
    }
    if(stage==37)wait=attempts<5;
    if(stage==33)wait=!smoke_display_checks_.count("helper_window_arcarum_api") || auxiliary_windows_.size()!=1 || !auxiliary_windows_.begin()->second.loaded;
    if(stage==34)wait=!smoke_display_checks_.count("helper_window_arcarum_document");
    if(stage==50)wait=!smoke_display_checks_.count("helper_worker_panel_api");
    if(stage==52)wait=!helper_render_terminations_.count(helper_retired_);
    if(stage==54)wait=!auxiliary_windows_.empty() || !helper_render_terminations_.count(helper_arcarum_);
    if(stage==55)wait=tabs_.count(helper_crash_retired_) || helpers_[1].id==helper_crash_retired_ || !helpers_[1].ready;
    if(stage==56)wait=!smoke_display_checks_.count("helper_crash_storage_retained");
    if(stage==57)wait=!helper_render_terminations_.count(0);
    if(stage==58)wait=!proxy_ || !proxy_->ready() || proxy_->busy() || !target_valid_;
    if(stage==59)wait=!smoke_display_checks_.count("helper_controller_read_only");
    if(stage==60)wait=!ready(secondary_id_) || !tabs_.at(secondary_id_).cooldown || !tabs_.at(secondary_id_).cooldown->ready();
    if(stage==61)wait=!helper_render_terminations_.count(helper_crash_secondary_);
    if(stage==64)wait=!helper_render_terminations_.count(1);
    if(stage==62)wait=!primary_document_ready_ || !target_valid_ || tabs_.at(1).browser->IsLoading() || tabs_.at(helper_crash_secondary_).browser->IsLoading() ||
      tabs_.at(1).completed_loads<=helper_crash_main_loads_ || tabs_.at(helper_crash_secondary_).completed_loads<=helper_crash_side_loads_;
    if(stage==63)wait=secondary_id_!=0;
    if(wait) {
      if(attempts>=100) {
        std::cout<<"SHELL diagnostic_helper_timeout="<<stage<<std::endl;
        std::cout<<"SHELL diagnostic_helper_ready="<<ready(1)<<","<<bool(proxy_)<<","<<(proxy_ && proxy_->ready())<<","<<(proxy_ && proxy_->busy())<<","<<(proxy_ && proxy_->verified())<<std::endl;
        if(stage==22)std::cout<<"SHELL diagnostic_helper_export="<<bool(smoke_input_)<<","<<(smoke_input_ && smoke_input_->complete())<<","<<(smoke_input_ && smoke_input_->success())<<","<<smoke_download_dialogs_<<","<<smoke_download_blob_complete_<<std::endl;
        if(stage==36)std::cout<<"SHELL diagnostic_helper_focus="<<NSApp.isActive<<","<<auxiliary_windows_.size()<<std::endl;
        exit_code=1;CloseAll(true);return;
      }
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,int s,int a){self->HelperSmoke(s,a+1);},CefRefPtr<Shell>(this),stage,attempts),100);return;
    }
    if(exit_code) {CloseAll(true);return;}
    if(options_.helper_failure_fixture && stage==2){
      HelperWindowResult("helper_failure_detected",helpers_[0].failed && !helpers_[0].ready && !WindowSource(0) && !tabs_.at(helper_tarou_).view->IsVisible());
      HelperCheck(helper_tarou_,"helper_runtime_failure",R"sf(
        try{await import(chrome.runtime.getURL('assets/logic-Cvhg1Vbi.js'));return false;}
        catch(error){return error?.message==='Synthetic helper initialization failure';}
      )sf");
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->HelperSmoke(3,0);},CefRefPtr<Shell>(this)),100);return;
    }
    if(options_.helper_failure_fixture && stage==3){
      PrepareHelpers({},true);CloseAll(false);
      HelperWindowResult("helper_restore_close_deferred",helper_installing_ && helper_close_requested_ && !closing_);return;
    }
    if(stage==0) {
      // Raw fixtures and a modified installation must keep Chromium's warning.
      const bool compact = options_.helpers_installed && !options_.helper_failure_fixture;
      const auto command = CefCommandLine::GetGlobalCommandLine();
      HelperWindowResult("helper_debugger_policy",
          command->HasSwitch("silent-debugger-extension-api") == compact &&
          (!compact || command->GetSwitchValue("disable-extensions-except") == command->GetSwitchValue("load-extension")));
      const bool restored=!options_.helpers_installed || (helpers_[0].visible && helpers_[0].floating && helpers_[0].width==416 && helpers_[1].visible);
      std::cout<<"SHELL helper_layout_restore="<<restored<<std::endl;if(!restored)exit_code=1;
      HelperQueryTarget(1,0);
    }
    else if(stage==1) {
      if(!helpers_[0].visible)ToggleHelper(0);else CreateHelper(0);helper_tarou_=helpers_[0].id;
    } else if(stage==2) {
      HelperCheck(helper_tarou_,"helper_tarou",R"sf(
        const module=await import(chrome.runtime.getURL('assets/logic-Cvhg1Vbi.js'));
        for(let i=0;i<60;i++){
          if(document.querySelector('#content') && module.k.value===Number(location.search.slice(1))) {
            const game=await chrome.tabs.get(module.k.value);
            console.info('SF_HELPER_FLAGS '+Number(chrome.runtime.getManifest().name==='Tarou')+Number(game.url==='https://game.granbluefantasy.jp/#arcarum3/synthetic'));
            return chrome.runtime.getManifest().name==='Tarou' && game.url==='https://game.granbluefantasy.jp/#arcarum3/synthetic';
          }
          await new Promise(r=>setTimeout(r,50));
        }
        console.info('SF_HELPER_FLAGS '+Number(!!document.querySelector('#content'))+Number(module.k.value===Number(location.search.slice(1))));return false;
      )sf");
    } else if(stage==3) {
      if(!helpers_[1].visible)ToggleHelper(1);else CreateHelper(1);helper_arcarum_=helpers_[1].id;
    } else if(stage==4) {
      HelperCheck(helper_arcarum_,"helper_arcarum","const target="+std::to_string(helper_target_)+R"sf(;
        if(chrome.runtime.getManifest().name!=='arcarum-dungeon' || !document.querySelector('#map')) return false;
        const started=await chrome.runtime.sendMessage({type:'START_NETWORK_LISTEN',tabId:target});
        const status=await chrome.runtime.sendMessage({type:'LISTEN_STATUS'});
        const stopped=await chrome.runtime.sendMessage({type:'STOP_NETWORK_LISTEN'});
        const final=await chrome.runtime.sendMessage({type:'LISTEN_STATUS'});
        return started?.ok===true && status?.ok===true && status.listening && status.tabId===target && stopped?.ok===true && final?.ok===true && !final.listening;
      )sf");
    } else if(stage==5) {
      helper_worker_created_=helper_aux_created_;helper_worker_loads_=tabs_.at(helper_arcarum_).completed_loads;
      HelperCheck(helper_arcarum_,"helper_worker_panel_api",R"sf(
        const tab=await chrome.tabs.getCurrent(),win=await chrome.windows.getCurrent();
        const stored=await chrome.storage.local.get('panelWindowId');
        if(tab?.windowId!==win?.id || stored.panelWindowId!==win.id)return false;
        window.__starryfishWorkerPanel='retained';
        const opened=await chrome.runtime.sendMessage({type:'OPEN_PANEL'});
        const again=await chrome.runtime.sendMessage({type:'OPEN_PANEL'});
        const checked=await chrome.runtime.sendMessage({type:'RECHECK_PAGE'});
        const stopped=await chrome.runtime.sendMessage({type:'STOP_NETWORK_LISTEN'});
        const after=await chrome.windows.getCurrent();
        return opened?.ok===true && opened.windowId===win.id && again?.ok===true && again.windowId===win.id &&
          checked?.ok===true && checked.windowId===win.id && stopped?.ok===true && after?.id===win.id &&
          window.__starryfishWorkerPanel==='retained' && document.querySelector('#map')!==null;
      )sf");
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->HelperSmoke(50,0);},CefRefPtr<Shell>(this)),100);return;
    } else if(stage==50) {
      HelperWindowResult("helper_worker_panel_reused",helpers_[1].ready && helper_aux_created_==helper_worker_created_ &&
        auxiliary_windows_.empty() && tabs_.at(helper_arcarum_).completed_loads==helper_worker_loads_);
      Select(1);CommandAction(DualGame);
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->HelperSmoke(6,0);},CefRefPtr<Shell>(this)),100);return;
    }
    else if(stage==6) HelperQueryTarget(2,helper_target_);
    else if(stage==7) {
      Select(1);tabs_.at(1).browser->GetMainFrame()->LoadURL(kCooldownMainUrl);
      // The previous phase may have persisted the enabled overlay.
      if (!skill_enabled_) CommandAction(SkillCooldown);
      CaptureFixtureCall("gbf_capture_start");
    } else if(stage==8) {
      HelperCheck(helper_tarou_,"helper_host_target_attached","const targets=await chrome.debugger.getTargets();return targets.some(t=>t.tabId==="+std::to_string(helper_target_)+" && t.attached);");
    } else if(stage==9) {
      const auto expected=helper_origins_[0]+"/src/views/sidePanel/main.html?"+std::to_string(helper_target_);
      HelperCheck(helper_tarou_,"helper_debugger","const result=await "+std::string(kTarouDebuggerBindingScript)+"("+std::to_string(helper_target_)+",'"+expected+"');return result==='ready';");
    } else if(stage==10) {
      // Compare both renderer viewports against their native browser views
      // while attached. The raw fixture is the positive infobar control.
      const auto game = tabs_.at(1).view->GetBounds().height;
      const auto panel = tabs_.at(helper_tarou_).view->GetBounds().height;
      const bool compact = options_.helpers_installed;
      HelperWindowResult("helper_debugger_status", helpers_[0].ready &&
          FeatureMenuItem(DisconnectTarou).hidden == !compact &&
          helpers_[0].status->GetText() == (compact ? "太郎 · 已连接" : "太郎"));
      HelperCheck(helper_tarou_, "helper_debugger_viewports",
          "const target={tabId:" + std::to_string(helper_target_) + "},game=" + std::to_string(game) +
          ",panel=" + std::to_string(panel) + ",compact=" + (compact ? "true" : "false") + R"sf(;
          const reply=await chrome.debugger.sendCommand(target,'Runtime.evaluate',
              {expression:'window.innerHeight',returnByValue:true});
          const heights=[game-reply.result.value,panel-window.innerHeight];
          return game>0 && panel>0 && heights.every(h=>compact ? Math.abs(h)<=1 : h>=20);
      )sf");
      stage=64;
    } else if(stage==65) {
      stage=10;
      HelperCheck(helper_tarou_,"helper_network_event","const target={tabId:"+std::to_string(helper_target_)+R"sf(};
        let listener, timer;
        const received=new Promise(resolve=>{
          listener=(source,method,params)=>{if(source.tabId===target.tabId && method==='Network.responseReceived' && params?.response?.url?.includes('/rest/raid/start.json?helper=synthetic')) resolve(true);};
          chrome.debugger.onEvent.addListener(listener);timer=setTimeout(()=>resolve(false),3000);
        });
        try {
          const body=await chrome.debugger.sendCommand(target,'Runtime.evaluate',{expression:"fetch('/rest/raid/start.json?helper=synthetic').then(r=>r.json()).then(v=>!!v.ability)",awaitPromise:true,returnByValue:true});
          return body?.result?.value===true && await received;
        } finally {clearTimeout(timer);chrome.debugger.onEvent.removeListener(listener);}
      )sf");
    } else if(stage==11) {
      const bool both=tabs_.at(1).cooldown && tabs_.at(1).cooldown->completions()>0 && CaptureFixtureBodies()>0;
      std::cout<<"SHELL helper_host_coexist="<<both<<std::endl;if(!both) exit_code=1;
      helper_capture_before_=CaptureFixtureBodies();helper_cd_before_=tabs_.at(1).cooldown->completions();
      if (options_.helpers_installed) {
        CommandAction(DisconnectTarou);
        stage=65;
      } else {
        HelperCheck(helper_tarou_,"helper_debugger_detached","await chrome.debugger.detach({tabId:"+std::to_string(helper_target_)+"});return true;");
      }
    } else if (stage==66) {
      const auto& pane = helpers_[0];
      HelperWindowResult("helper_disconnect_ui", pane.disconnected && !pane.ready &&
          FeatureMenuItem(DisconnectTarou).hidden && pane.status->GetText()=="太郎 · 已断开");
      HelperCheck(helper_tarou_, "helper_debugger_detached",
          "const tabId=" + std::to_string(helper_target_) + R"sf(;
          try { await chrome.debugger.sendCommand({tabId},'Runtime.getIsolateId'); }
          catch (error) { return error.message==='Debugger is not attached to the tab with id: '+tabId+'.'; }
          return false;
      )sf");
      stage=11;
    } else if(stage==12) CaptureFixtureFetch(1);
    else if(stage==13) {
      const bool retained=tabs_.at(1).cooldown->completions()>helper_cd_before_ && CaptureFixtureBodies()>helper_capture_before_;
      std::cout<<"SHELL helper_host_after_detach="<<retained<<std::endl;if(!retained) exit_code=1;
      HelperCheck(helper_tarou_,"helper_storage_tarou",HelperStorageProbe());
    } else if(stage==14) HelperCheck(helper_arcarum_,"helper_storage_arcarum",HelperStorageProbe());
    else if(stage==15)HelperCheck(helper_tarou_,"helper_panel_token","window.__starryfishSyntheticPanel='retained';return true;");
    else if(stage==16){Select(1);if(dual_)ToggleDual();}
    else if(stage==17){
      const auto work=window_->GetDisplay()->GetWorkArea();window_->SetBounds(CefRect(work.x+8,work.y+40,640,std::min(680,work.height-48)));
      const auto primary=GameBounds(false);auto& pane=helpers_[0];auto& tab=tabs_.at(pane.id);
      const auto browser=tab.browser;const auto view=tab.view;const auto frame=browser->GetMainFrame()->GetIdentifier().ToString();
      const auto native=NativeWindow(tab.window);const auto main=NativeWindow(window_);
      const int source=pointer_game_,command=command_view_,selected=selected_;
      bool layout=pane.floating && !native.parentWindow && SetHelperWidth(0,280);
      std::cout<<"SHELL diagnostic_helper_layout_initial="<<pane.floating<<","<<bool(native.parentWindow)<<","<<layout<<std::endl;
      ToggleHelper(0);ToggleHelper(0);Input(pane.id);Input(helpers_[1].id);
      HelperCommand(0,0);const auto docked=GameBounds(false);
      std::cout<<"SHELL diagnostic_helper_layout_dock="<<pane.floating<<","<<(native.parentWindow==main)<<","<<(docked==primary)<<","<<primary.x<<","<<primary.y<<","<<primary.width<<","<<docked.x<<","<<docked.y<<","<<docked.width<<std::endl;
      layout=layout && !pane.floating && native.parentWindow==main && docked==primary;
      layout=layout && SetHelperWidth(0,296) && GameBounds(false)==primary;
      window_->SetSize(CefSize(640,window_->GetSize().height));ToggleHelper(0);
      const bool shrunk_hide=!pane.visible && window_->GetSize().width>=640;
      ToggleHelper(0);layout=layout && shrunk_hide && pane.visible;
      HelperCommand(0,0);
      std::cout<<"SHELL diagnostic_helper_layout_float="<<pane.floating<<","<<bool(native.parentWindow)<<","<<(GameBounds(false)==primary)<<std::endl;
      const bool width_saved=SetHelperWidth(0,416);
      layout=layout && pane.floating && !native.parentWindow && GameBounds(false)==primary && width_saved;
      layout=layout && tab.browser==browser && tab.view==view && browser->GetMainFrame()->GetIdentifier()==frame &&
          pointer_game_==source && command_view_==command && selected_==selected;
      std::cout<<"SHELL helper_panel_layout="<<layout<<std::endl;if(!layout)exit_code=1;
      HelperCheck(helper_tarou_,"helper_panel_document","return window.__starryfishSyntheticPanel==='retained' && document.querySelector('#content')!==null;");
      helper_frame_=frame;browser->GetMainFrame()->LoadURL(helper_origins_[0]+"/manifest.json");
    }else if(stage==18){
      auto& pane=helpers_[0];auto& tab=tabs_.at(pane.id);
      const bool scoped=tab.browser->GetMainFrame()->GetIdentifier()==helper_frame_ && tab.browser->GetMainFrame()->GetURL()==tab.url &&
          !AllowedForTab(pane.id,helper_origins_[0]+"/src/views/sidePanel/main.html?"+std::to_string(pane.target==2147483647?pane.target-1:pane.target+1),false,false) &&
          !AllowedForTab(pane.id,"https://game.granbluefantasy.jp/",false,false);
      std::cout<<"SHELL helper_navigation_scope="<<scoped<<std::endl;if(!scoped)exit_code=1;
      helper_retired_=pane.id;helper_late_reply_=false;
      helper_crash_pending_=pane.document->Call("await new Promise(resolve=>setTimeout(resolve,250));return 'ready';",[self=CefRefPtr<Shell>(this)](bool success,const std::string&){self->helper_late_reply_|=success;});
      HelperWindowResult("helper_renderer_crash_requested",helper_crash_pending_ && tab.browser->GetHost()->ExecuteDevToolsMethod(0,"Page.crash",CefDictionaryValue::Create())>0);
      stage=51;
    }else if(stage==52){
      const auto& pane=helpers_[0];
      HelperWindowResult("helper_failure_cancels_pending",helper_render_terminations_[helper_retired_]==1 && pane.failed && !pane.ready && !WindowSource(0) &&
        !tabs_.at(pane.id).view->IsVisible() && !pane.document->busy() && !tarou_binding_.Shows(pane.id,pane.target) && !tarou_binding_.MayCreate(pane.target));
      stage=36;
    }else if(stage==37){
      auto& pane=helpers_[0];const bool failed=pane.failed && !pane.ready && !helper_late_reply_;
      HelperWindowResult("helper_failure_stays_failed",failed);
      HelperCommand(0,2);
      HelperWindowResult("helper_singleton_retire",failed && pane.id==helper_retired_ && tabs_.at(pane.id).closing && tarou_binding_.slot()==pane.id && !tarou_binding_.MayCreate(pane.target));
      stage=18;
    }else if(stage==19){
      helper_tarou_=helpers_[0].id;
      HelperCheck(helper_tarou_,"helper_retry_document","const module=await import(chrome.runtime.getURL('assets/logic-Cvhg1Vbi.js'));const contexts=await chrome.runtime.getContexts({});return module.k.value==="+std::to_string(primary_target_)+
          " && contexts.filter(c=>c.documentUrl?.includes('/src/views/sidePanel/main.html')).length===1 && window.__starryfishSyntheticPanel===undefined;");
    }else if(stage==20){
      helper_window_pointer_=pointer_game_;helper_window_command_=command_view_;helper_window_selected_=selected_;
      HelperCheck(helper_tarou_,"helper_window_api",R"sf(
        const created=await chrome.windows.create({url:chrome.runtime.getURL('src/views/popup/main.html?ExportRecord'),type:'popup',width:800,height:600});
        return Number.isInteger(created?.id) && created.id>0;
      )sf");
    }else if(stage==21){
      const auto found=std::find_if(auxiliary_windows_.begin(),auxiliary_windows_.end(),[](const auto& item){return item.second.loaded;});
      helper_aux_browser_=found->first;const auto& window=found->second;
      const bool source=window.source==0 && window.entry_role==0 && window.begun && window.access->allowed &&
          window.page==helper_origins_[0]+"/src/views/popup/main.html?ExportRecord" && WindowSource(0);
      std::cout<<"SHELL helper_window_source="<<source<<std::endl;if(!source){exit_code=1;CloseAll(true);return;}
      helper_evaluation_key_="helper_window_document";helper_evaluation_=new FixtureEvaluation;
      helper_evaluation_->Send(window.browser,R"sf((async()=>{
        for(let i=0;i<60;++i){
          const button=document.querySelector('div[fixed][right-20px]'),hit=document.elementFromPoint(innerWidth-48,320);
          if(document.querySelector('#record-container') && button && (button===hit || button.contains(hit)))return location.search==='?ExportRecord' && chrome.runtime.getManifest().name==='Tarou';
          await new Promise(r=>setTimeout(r,50));
        }return false;
      })())sf");
    }else if(stage==22){
      const auto found=auxiliary_windows_.find(helper_aux_browser_);
      if(!helper_window_export_started_){
        helper_window_export_started_=true;smoke_download_kind_="helper-png";
        smoke_download_root_=PrivateDirectory::CreateUnder(options_.root->path(),options_.helper_restored_fixture?"HelperDownloads-restored":options_.helper_storage_resume?"HelperDownloads-resume":options_.helpers_installed?"HelperDownloads-installed":"HelperDownloads-fresh");
        smoke_input_=new FixtureInput;const int x=static_cast<int>(AuxiliaryNativeWindow(found->second.browser).contentView.bounds.size.width)-48;
        smoke_input_->Send(found->second.browser,"left",x,320);
        CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->HelperSmoke(22,0);},CefRefPtr<Shell>(this)),100);return;
      }
      HelperWindowResult("helper_window_download",smoke_input_ && smoke_input_->complete() && smoke_input_->success() && smoke_download_dialogs_==1 && smoke_download_blob_complete_);
      const bool scope=found!=auxiliary_windows_.end() && AuxiliaryNavigation(found->second.browser,found->second.browser->GetMainFrame(),helper_origins_[0]+"/manifest.json") &&
          AuxiliaryNavigation(found->second.browser,found->second.browser->GetMainFrame(),helper_origins_[0]+"/src/views/popup/main.html?Debug");
      HelperWindowResult("helper_window_scope",scope);if(!scope){CloseAll(true);return;}
      helper_aux_created_before_=helper_aux_created_;helper_aux_closed_before_=helper_aux_closed_;
      HelperBrowserCheck(found->second.browser,"helper_window_nested_api",R"sf(
        try{await chrome.windows.create({url:location.href,type:'popup',setSelfAsOpener:true});}catch(_){}return true;
      )sf");
    }else if(stage==23){
      HelperWindowResult("helper_window_nested",auxiliary_windows_.size()==1 && auxiliary_windows_.count(helper_aux_browser_));
      helper_aux_created_before_=helper_aux_created_;helper_aux_closed_before_=helper_aux_closed_;
      HelperCheck(helper_arcarum_,"helper_window_foreign_api","try{await chrome.windows.create({url:'"+helper_origins_[0]+"/src/views/popup/main.html?ExportRecord',type:'popup',setSelfAsOpener:true});}catch(_){}return true;");
    }else if(stage==24){
      HelperWindowResult("helper_window_foreign",auxiliary_windows_.size()==1 && auxiliary_windows_.count(helper_aux_browser_));
      helper_aux_created_before_=helper_aux_created_;helper_aux_closed_before_=helper_aux_closed_;
      HelperCheck(helper_tarou_,"helper_window_unknown_api",R"sf(
        try{await chrome.windows.create({url:chrome.runtime.getURL('src/views/popup/main.html?Debug'),type:'popup',setSelfAsOpener:true});}catch(_){}return true;
      )sf");
    }else if(stage==25){
      HelperWindowResult("helper_window_unknown",auxiliary_windows_.size()==1 && auxiliary_windows_.count(helper_aux_browser_));
      helper_aux_created_before_=helper_aux_created_;helper_aux_closed_before_=helper_aux_closed_;
      HelperCheck(helper_tarou_,"helper_window_noopener_api",R"sf(
        try{await chrome.windows.create({url:chrome.runtime.getURL('src/views/popup/main.html?ExportRecord'),type:'normal',setSelfAsOpener:false});}catch(_){}return true;
      )sf");
    }else if(stage==26){
      HelperWindowResult("helper_window_noopener",auxiliary_windows_.size()==1 && auxiliary_windows_.count(helper_aux_browser_));
      auxiliary_windows_.at(helper_aux_browser_).browser->GetHost()->CloseBrowser(true);
    }else if(stage==27){
      HelperWindowResult("helper_window_closed",!popups_.count(helper_aux_browser_));
      HelperCheck(helper_tarou_,"helper_window_four_api",R"sf(
        const ids=[];for(let i=0;i<4;++i){const w=await chrome.windows.create({url:chrome.runtime.getURL('src/views/popup/main.html?ExportRecord'),type:'popup',width:600,height:400});ids.push(w?.id);}
        return ids.every(Number.isInteger) && new Set(ids).size===4;
      )sf");
    }else if(stage==28){
      helper_aux_created_before_=helper_aux_created_;helper_aux_closed_before_=helper_aux_closed_;
      HelperCheck(helper_tarou_,"helper_window_fifth_api",R"sf(
        try{await chrome.windows.create({url:chrome.runtime.getURL('src/views/popup/main.html?ExportRecord'),type:'popup'});}catch(_){}return true;
      )sf");
    }else if(stage==29){
      const bool capacity=auxiliary_windows_.size()==gbrowser::helper::kWindowLimit && pointer_game_==helper_window_pointer_ && command_view_==helper_window_command_ && selected_==helper_window_selected_;
      HelperWindowResult("helper_window_capacity",capacity);
      helper_aux_browser_=auxiliary_windows_.begin()->first;
      std::cout<<"SHELL activation_requested=1"<<std::endl;
      stage=35;
    }else if(stage==36){
      // AppKit focus changes must finish before testing the menu's close route.
      CommandAction(CloseTab);stage=29;
    }else if(stage==30){
      HelperWindowResult("helper_window_released",auxiliary_windows_.size()==3 && !auxiliary_windows_.count(helper_aux_browser_) && !popups_.count(helper_aux_browser_));
      HelperCheck(helper_tarou_,"helper_window_replace_api",R"sf(
        const w=await chrome.windows.create({url:chrome.runtime.getURL('src/views/popup/main.html?ExportRecord'),type:'popup'});return Number.isInteger(w?.id);
      )sf");
    }else if(stage==31){
      HelperWindowResult("helper_window_replaced",auxiliary_windows_.size()==4);
      std::vector<CefRefPtr<CefBrowser>> windows;for(const auto& [id,window]:auxiliary_windows_)windows.push_back(window.browser);
      for(const auto& browser:windows)browser->GetHost()->CloseBrowser(true);
    }else if(stage==32){
      HelperCheck(helper_arcarum_,"helper_window_arcarum_api",R"sf(
        const w=await chrome.windows.create({url:chrome.runtime.getURL('src/panel/index.html'),type:'popup'});return Number.isInteger(w?.id);
      )sf");
    }else if(stage==33){
      const auto& window=auxiliary_windows_.begin()->second;
      HelperWindowResult("helper_window_arcarum_source",window.source==1 && window.entry_role==1 && window.page==HelperPage(1));
      HelperBrowserCheck(window.browser,"helper_window_arcarum_document","return chrome.runtime.getManifest().name==='arcarum-dungeon' && document.querySelector('#map')!==null;");
    }else if(stage==34){
      const auto& window=auxiliary_windows_.begin()->second;
      helper_crash_access_=window.access;helper_crash_aux_id_=window.browser->GetIdentifier();
      HelperWindowResult("helper_aux_crash_requested",window.browser->GetHost()->ExecuteDevToolsMethod(0,"Page.crash",CefDictionaryValue::Create())>0);
      stage=53;
    }else if(stage==54){
      HelperWindowResult("helper_window_source_revoked",helpers_[1].failed && !helpers_[1].ready && !helper_crash_access_->allowed && !popups_.count(helper_crash_aux_id_));
      HelperWindowResult("helper_aux_renderer_terminated",helper_aux_terminations_.count(helper_crash_aux_id_)==1);
      helper_crash_retired_=helpers_[1].id;HelperCommand(1,2);
    }else if(stage==55){
      helper_arcarum_=helpers_[1].id;
      HelperCheck(helper_arcarum_,"helper_crash_storage_retained","const data=await chrome.storage.local.get('__starryfishSyntheticHelper');const contexts=await chrome.runtime.getContexts({});return data.__starryfishSyntheticHelper==='synthetic-retained-v1' && contexts.filter(c=>c.documentUrl?.endsWith('/src/panel/index.html')).length===1;");
    }else if(stage==56){
      HelperWindowResult("helper_crash_recovered",WindowSource(1) && !helpers_[1].failed && auxiliary_windows_.empty());
      helper_crash_proxy_reloads_=proxy_reloads_;helper_crash_preference_=options_.profiles->OpenProfile(options_.profiles->selected())->Read("proxy-choice.state");
      HelperWindowResult("helper_controller_crash_requested",tabs_.at(0).browser->GetHost()->ExecuteDevToolsMethod(0,"Page.crash",CefDictionaryValue::Create())>0);
    }else if(stage==57){
      HelperWindowResult("helper_controller_revoked",controller_crashed_ && !proxy_->ready() && !proxy_->verified() && !target_valid_ &&
        !WindowSource(0) && !WindowSource(1) && auxiliary_windows_.empty());
      CommandAction(ProxyMenu);
    }else if(stage==58){
      HelperWindowResult("helper_controller_recovered",!controller_crashed_ && !proxy_->verified() && proxy_reloads_==helper_crash_proxy_reloads_ && helper_crash_preference_.has_value() &&
        options_.profiles->OpenProfile(options_.profiles->selected())->Read("proxy-choice.state")==helper_crash_preference_);
      HelperBrowserCheck(tabs_.at(0).browser,"helper_controller_read_only","const state=await chrome.proxy.settings.get({incognito:false});return state?.value?.mode==='direct' && window.__gbrowserProxyActionOperation===undefined;");
    }else if(stage==59){
      const auto work=window_->GetDisplay()->GetWorkArea();window_->SetBounds(CefRect(work.x+work.width-640,work.y+40,640,std::min(680,work.height-48)));
      Select(1);ToggleDual();
    }else if(stage==60){
      helper_crash_secondary_=secondary_id_;
      auto& side=tabs_.at(secondary_id_);auto& main=tabs_.at(1);
      helper_crash_main_epoch_=main.navigation_epoch;helper_crash_side_epoch_=side.navigation_epoch;
      helper_crash_main_loads_=main.completed_loads;helper_crash_side_loads_=side.completed_loads;
      HelperWindowResult("helper_crash_cooldown_present",main.cooldown && main.cooldown->snapshot().cells[0][0]!=gbrowser::cooldown::kUnknown);
      HelperWindowResult("helper_game_crash_requested",side.browser->GetHost()->ExecuteDevToolsMethod(0,"Page.crash",CefDictionaryValue::Create())>0);
    }else if(stage==61){
      if(!helper_render_terminations_.count(1))tabs_.at(1).browser->GetHost()->ExecuteDevToolsMethod(0,"Page.crash",CefDictionaryValue::Create());
      stage=63;
    }else if(stage==64){
      const auto& side=tabs_.at(helper_crash_secondary_);const auto& main=tabs_.at(1);
      HelperWindowResult("helper_game_crash_revoked",!primary_document_ready_ && !target_valid_ && main.navigation_epoch>helper_crash_main_epoch_ &&
        side.navigation_epoch>helper_crash_side_epoch_ && !main.cache_view->allowed && !side.cache_view->allowed &&
        !WindowSource(0) && !WindowSource(1) && auxiliary_windows_.empty());
      const auto cleared=[](const Tab& tab){return tab.cooldown && !tab.cooldown->pending() && !tab.cooldown->pending_bodies() &&
        tab.cooldown->snapshot().cells==gbrowser::cooldown::Snapshot().cells;};
      HelperWindowResult("helper_crash_cooldown_cleared",cleared(main) && cleared(side));
      // Recovery is an explicit reload of each affected view, with no action replay.
      main.browser->Reload();side.browser->Reload();
      stage=61;
    }else if(stage==62){
      HelperWindowResult("helper_game_crash_recovered",secondary_id_==helper_crash_secondary_ && primary_target_==helper_target_ &&
        tabs_.at(1).browser->GetMainFrame()->GetURL()==kCooldownMainUrl && tabs_.at(secondary_id_).browser->GetMainFrame()->GetURL()==kCooldownMainUrl);
      ToggleDual();
    }else if(stage==63){stage=34;
    }else if(stage==35){
      if(options_.helpers_installed){CloseAll(true);return;}
      PrepareHelpers({options_.helper_fixture->path()/"tarou.zip",options_.helper_fixture->path()/"arcarum-dungeon.zip"});
      CloseAll(false);
      const bool deferred=helper_installing_ && helper_close_requested_ && !closing_;
      std::cout<<"SHELL helper_install_close_deferred="<<deferred<<std::endl;if(!deferred){exit_code=1;CloseAll(true);}return;
    } else {CloseAll(true);return;}
    CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,int s){self->HelperSmoke(s+1,0);},CefRefPtr<Shell>(this),stage),100);
  }
  std::string HelperStorageProbe() const {
    return "const key='__starryfishSyntheticHelper';const before=await chrome.storage.local.get(key);if("+
        std::string(options_.helper_storage_resume?"before[key]!=='synthetic-retained-v1'":"before[key]!==undefined")+
        ")return false;await chrome.storage.local.set({[key]:'synthetic-retained-v1'});return true;";
  }
  bool BeforeFixtureDownload(CefRefPtr<CefDownloadItem> item,const CefString& name) {
    const bool blob=smoke_download_kind_=="blob" && item->GetURL().ToString().rfind("blob:"+proxy_url_.substr(0,proxy_url_.rfind('/')+1),0)==0;
    const bool helper_png=smoke_download_kind_=="helper-png" && item->GetURL().ToString().rfind("data:image/png;base64,",0)==0;
    if(!smoke_download_root_ || (!blob && !helper_png && item->GetURL()!=options_.fixture_origin+"/download-"+smoke_download_kind_)) return false;
    const auto leaf=name.ToString();
    const bool safe=!leaf.empty() && leaf.size()<256 && leaf.find_first_of("/\\")==leaf.npos && leaf!="." && leaf!="..";
    std::cout<<"SHELL download_name="<<safe<<std::endl;if(!safe) exit_code=1;
    return safe;
  }
  bool FixtureDownloadDialog(cef_file_dialog_mode_t mode,CefRefPtr<CefFileDialogCallback> callback) {
    if(mode!=FILE_DIALOG_SAVE || !smoke_download_root_) {callback->Cancel();return true;}
    ++smoke_download_dialogs_;
    if(smoke_download_kind_=="dialog-cancel") {smoke_download_dialog_canceled_=true;callback->Cancel();return true;}
    try {
      smoke_download_root_->Verify();
      const std::string leaf=smoke_download_kind_=="complete"?"complete.bin":smoke_download_kind_=="blob"?"export.json":smoke_download_kind_=="helper-png"?"export.png":"cancel.bin";
      if(smoke_download_root_->Read(leaf)) throw StorageFailure();
      callback->Continue({(smoke_download_root_->path()/leaf).string()});
    } catch(...) {exit_code=1;callback->Cancel();}
    return true;
  }
  void FixtureDownloadUpdated(CefRefPtr<CefDownloadItem> item,CefRefPtr<CefDownloadItemCallback> callback) {
    if(!smoke_download_root_) {if(item->IsInProgress()) callback->Cancel();return;}
    const auto url=item->GetURL().ToString();
    if(smoke_download_kind_=="helper-png" && url.rfind("data:image/png;base64,",0)==0 && item->IsComplete()){
      try{const auto bytes=smoke_download_root_->Read("export.png",8*1024*1024);smoke_download_blob_complete_=bytes && bytes->size()>8 && bytes->substr(0,8)=="\x89PNG\r\n\x1a\n";}catch(...){}
      if(!smoke_download_blob_complete_)exit_code=1;
    }
    if(url.rfind("blob:"+proxy_url_.substr(0,proxy_url_.rfind('/')+1),0)==0 && item->IsComplete() && !smoke_download_blob_complete_) {
      try {smoke_download_blob_complete_=smoke_download_root_->Read("export.json")=="{\"synthetic_export\":true}";}catch(...) {}
      std::cout<<"SHELL download_blob_complete="<<smoke_download_blob_complete_<<std::endl;if(!smoke_download_blob_complete_) exit_code=1;
    }
    if(url==options_.fixture_origin+"/download-complete" && item->IsComplete() && !smoke_download_complete_) {
      try {smoke_download_complete_=smoke_download_root_->Read("complete.bin",128*1024)==std::string(65536,'d');}catch(...) {}
      std::cout<<"SHELL download_complete="<<smoke_download_complete_<<std::endl;if(!smoke_download_complete_) exit_code=1;
    }
    if(url==options_.fixture_origin+"/download-dialog-cancel" && item->IsCanceled()) smoke_download_terminal_cancel_=true;
    if(url==options_.fixture_origin+"/download-cancel") {
      if(item->IsInProgress() && item->GetReceivedBytes()>0 && !smoke_download_cancel_requested_) {
        if(!smoke_download_pause_requested_) {
          smoke_download_pause_requested_=true;smoke_download_pause_bytes_=item->GetReceivedBytes();callback->Pause();return;
        }
        if(item->IsPaused()) {
          if(!smoke_download_pause_observed_) {
            smoke_download_pause_observed_=true;std::cout<<"SHELL download_pause=1"<<std::endl;callback->Resume();
          }
          return;
        }
        if(!smoke_download_pause_observed_ || item->GetReceivedBytes()<=smoke_download_pause_bytes_) return;
        std::cout<<"SHELL download_resume=1"<<std::endl;
        smoke_download_cancel_requested_=true;
        const bool unpublished=!std::filesystem::exists(smoke_download_root_->path()/"cancel.bin");
        std::cout<<"SHELL download_partial_hidden="<<unpublished<<std::endl;if(!unpublished) exit_code=1;
        callback->Cancel();
      }
      if(item->IsCanceled()) smoke_download_canceled_=true;
    }
  }
  void ProbeBuiltinScripts() {
    for(const auto* key:{"builtin_scripts","builtin_storage","builtin_bridge"}) smoke_display_sources_[key]=selected_;
    const auto frame=Current()->browser->GetMainFrame();
    frame->ExecuteJavaScript(std::string(R"sf((()=>{
      const report=(key,ok)=>console.info('SF_DISPLAY '+key+'='+(ok?1:0));
      report('builtin_scripts',window.BLHXFY===true && typeof window.GM_xmlhttpRequest==='function' &&
        document.querySelectorAll('#gbf-bookmark-lacia').length===1 && document.querySelectorAll('#gbf-bookmark-lacia a.bookmark-item-lacia').length>0);
      try {
        const data=JSON.parse(localStorage.getItem('gbf-bookmark:data')),config=JSON.parse(localStorage.getItem('gbf-bookmark:config'));
        const existing=)sf")+(options_.smoke_resume?"true":"false")+R"sf(;
        const valid=Array.isArray(data) && data.length>0 && config && typeof config.position==='string' &&
          (existing?data[0].name==='Synthetic retained bookmark' && config.hideDelay===7:data[0].name!=='Synthetic retained bookmark');
        if(valid && !existing) {data[0].name='Synthetic retained bookmark';config.hideDelay=7;
          localStorage.setItem('gbf-bookmark:data',JSON.stringify(data));localStorage.setItem('gbf-bookmark:config',JSON.stringify(config));}
        report('builtin_storage',valid);
      } catch(_) {report('builtin_storage',false);}
      try {GM_xmlhttpRequest({url:'https://fixture.starryfish.invalid/not-allowed',method:'POST',data:'{}',
        headers:{'Content-Type':'application/json'},onload:()=>report('builtin_bridge',false),
        onerror:e=>report('builtin_bridge',e.error==='Translation request failed or was not allowed')});}
      catch(_) {report('builtin_bridge',false);}
    })())sf",frame->GetURL(),0);
  }
  void CacheFixtureLoad(const std::string& key,const std::string& url,bool cookie=false) {
    if(url==kCachePublicUrl) {
      if(smoke_cache_tab_) CloseTabId(smoke_cache_tab_);
      Select(1);AddTab(kDisplayFixtureUrl,false);smoke_cache_tab_=selected_;
    }
    CacheFixtureReady(key,url,cookie,0);
  }
  void CacheFixtureReady(const std::string& key,const std::string& url,bool cookie,int attempts) {
    auto tab=Current();
    if(tab && tab->browser && !tab->browser->IsLoading() && tab->completed_loads>0) {CacheFixtureScript(key,url,cookie);return;}
    if(attempts>=100) {exit_code=1;CloseAll(true);return;}
    CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,std::string key,std::string url,bool cookie,int attempts) {
      self->CacheFixtureReady(key,url,cookie,attempts);
    },CefRefPtr<Shell>(this),key,url,cookie,attempts+1),50);
  }
  void CacheFixtureScript(const std::string& key,const std::string& url,bool cookie) {
    smoke_display_sources_[key]=selected_;
    const auto frame=Current()->browser->GetMainFrame();
    frame->ExecuteJavaScript(std::string(key=="cache_cookie_seed_body"?"document.cookie='synthetic_cache=;max-age=0;path=/;Secure';":cookie?"document.cookie='synthetic_cache=1;path=/;Secure';":"")+
        "(()=>{const s=document.createElement('script');s.crossOrigin='anonymous';s.src='"+url+"';s.onload=()=>{console.info('SF_DISPLAY "+key+"='+((s.dataset.executed==='1')?1:0));s.remove()};s.onerror=()=>console.info('SF_DISPLAY "+key+"=0');document.head.append(s)})()",frame->GetURL(),0);
  }
  void DisplayResult(int id,const std::string& message) {
    if(options_.helper_fixture && (id==helper_tarou_ || id==helper_arcarum_)) {
      if(message.rfind("SF_HELPER_FLAGS ",0)==0 && message.size()==18 && message.find_first_not_of("01",16)==message.npos)
        std::cout<<"SHELL diagnostic_helper_flags="<<message.substr(16)<<std::endl;
      if(message.rfind("SF_HELPER_ERROR ",0)==0 && message.size()==17 && message.back()>='0' && message.back()<='3')
        std::cout<<"SHELL diagnostic_helper_error="<<message.back()<<std::endl;
    }
    if(options_.helper_fixture && id==0 && message.rfind("SF_HELPER_TARGET ",0)==0) {
      const auto value=message.substr(17);const auto split=value.find(':',2);
      if(split!=value.npos && value.size()<=72) {
        int target=0;const auto parsed=std::from_chars(value.data()+2,value.data()+split,target);
        const int generation=helper_target_?2:1;
        if(parsed.ec==std::errc{} && parsed.ptr==value.data()+split && target>0 &&
            value==std::to_string(generation)+":"+std::to_string(target)+":0:"+std::to_string(target)) {
          if(helper_target_) {const bool same=target==helper_target_;smoke_display_checks_["helper_target_retained"]=same;std::cout<<"SHELL helper_target_retained="<<same<<std::endl;if(!same) exit_code=1;}
          else {helper_target_=target;std::cout<<"SHELL helper_target=1"<<std::endl;}
        }
      }
      return;
    }
    constexpr char prefix[]="SF_DISPLAY ";
    if(message.rfind(prefix,0)!=0) return;
    const auto split=message.find('=',sizeof(prefix)-1);if(split==message.npos) return;
    const auto key=message.substr(sizeof(prefix)-1,split-(sizeof(prefix)-1));
    const auto found=smoke_display_sources_.find(key);
    if(found==smoke_display_sources_.end() || found->second!=id || smoke_display_checks_.count(key)) return;
    const bool passed=message.substr(split+1)=="1";smoke_display_checks_[key]=passed;
    std::cout<<"SHELL "<<key<<"="<<passed<<std::endl;if(!passed) exit_code=1;
  }
#endif
 private:
  void UpdateCacheView(Tab& tab) {
    const bool allowed=!closing_ && !tab.closing && !tab.controller && gbrowser::cache::GameDocument(tab.url) && !gbrowser::IsGbfLoginUrl(tab.url);
    if(tab.cache_view->allowed.exchange(allowed)!=allowed) ++tab.cache_view->epoch;
  }
  void UpdateCacheNetwork() {if(cache_) cache_->Network(!closing_ && proxy_ && proxy_->ready() && !proxy_->busy() && proxy_->verified());}
  void ToggleCache() {
    const bool enabled=!cache_enabled_;
    try {cache_settings_.Save(enabled?"STARRYFISH-CACHE-ON\n":"STARRYFISH-CACHE-OFF\n");}
    catch(...) {if(!options_.smoke) Alert(@"缓存设置保存未能确认，请重启后核对。");return;}
    cache_enabled_=enabled;if(cache_) cache_->Enable(enabled);
    FeatureMenuItem(CacheToggle).state=enabled?NSControlStateValueOn:NSControlStateValueOff;
  }
  void ConfigureCooldown(int id) {
    auto found=tabs_.find(id);if(found==tabs_.end()) return;auto& tab=found->second;
    const bool wanted=(skill_enabled_ || !capture_.Active().empty()) && !closing_ && !tab.closing && !tab.controller && tab.browser &&
        gbrowser::IsGbfPageUrl(tab.url) && !gbrowser::IsGbfLoginUrl(tab.url);
    if(!wanted) {if(tab.cooldown) {tab.cooldown->Detach();tab.cooldown=nullptr;}return;}
    if(tab.cooldown) {tab.cooldown->Listen(skill_enabled_);tab.cooldown->Tick();return;}
    const int browser_id=tab.browser->GetIdentifier();
    tab.cooldown=new CooldownObserver(tab.browser,[this,id,browser_id](const std::string& document) {
      const auto current=tabs_.find(id);
      if(closing_ || current==tabs_.end() || current->second.closing || !current->second.browser ||
          current->second.browser->GetIdentifier()!=browser_id || current->second.battle_route.empty() ||
          !gbrowser::IsGbfPageUrl(document) || gbrowser::IsGbfLoginUrl(document)) return false;
      const auto route=gbrowser::cooldown::BattleRoute(document);
      return route.empty() || route==current->second.battle_route;
    },gbrowser::cooldown::BattleResponse,[this](const gbrowser::cooldown::Snapshot&){RefreshCooldown();},
        &capture_,static_cast<size_t>(id),[this,id,browser_id](const std::string& document) {
          const auto current=tabs_.find(id);
          return !closing_ && current!=tabs_.end() && !current->second.closing && !current->second.controller && current->second.browser &&
              current->second.browser->GetIdentifier()==browser_id && gbrowser::IsGbfPageUrl(document) && !gbrowser::IsGbfLoginUrl(document);
        },skill_enabled_);
  }
  void CaptureTick() {
    if(!window_) return;
    UpdateCacheNetwork();ConfigureViewZoom();
    try {
      for(const auto& [id,tab]:tabs_) {
        ConfigureCooldown(id);
        if(!closing_ && !tab.closing && tab.game_ui && (id==selected_ || (dual_ && tab.secondary))) tab.game_ui->Poll();
      }
      const auto status=capture_.Current();
      std::string label;
      if(status.state=="active") label=status.mode=="rolling"?
          " · 网络持续采集中（保留最近10分钟，菜单可停止）":" · 网络采集中（菜单可停止）";
      else if(status.state=="cleared") label=" · 抓取已清除";
      else if(status.state!="idle") label=" · 抓取已停止";
      if(label!=capture_label_) {
        capture_label_=label;
        window_->SetTitle("StarryFish — 开发候选"+label);
      }
    } catch(...) {capture_.Stop();}
    CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self){self->CaptureTick();},CefRefPtr<Shell>(this)),100);
  }
  void RefreshCooldown() {
    if(!skill_overlay_ || !window_ || !contents_) return;
    if(pointer_game_!=selected_ && !(dual_ && pointer_game_==secondary_id_)) pointer_game_=selected_;
    const auto found=tabs_.find(pointer_game_);
    const bool live=found!=tabs_.end() && !found->second.closing && found->second.cooldown && !found->second.battle_route.empty();
    skill_overlay_->Update(live?found->second.cooldown->snapshot():gbrowser::cooldown::Snapshot{},
        found!=tabs_.end() && found->second.secondary,dark_);
    const auto area=contents_->GetBoundsInScreen();
    skill_overlay_->Align((__bridge void*)window_->GetWindowHandle(),{area.x,area.y,area.width,area.height},skill_enabled_ && !closing_);
  }
  void CooldownTick(uint64_t generation) {
    if(generation!=skill_tick_ || !skill_enabled_ || closing_ || !window_) return;
    RefreshCooldown();
    CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,uint64_t value){self->CooldownTick(value);},CefRefPtr<Shell>(this),generation),100);
  }
  void ToggleCooldown() {
    if (!skill_settings_) { Alert(@"技能 CD 设置无法读取，已保留原文件。"); return; }
    try {
      skill_settings_->Save(starryfish::browser::EncodeSkillOverlay(!skill_enabled_));
    } catch (...) {
      Alert(@"无法保存技能 CD 设置，已保留当前状态。");
      return;
    }
    skill_enabled_=!skill_enabled_;
    ApplyCooldown();
  }
  void ApplyCooldown() {
    if(skill_enabled_ && !skill_overlay_) skill_overlay_=std::make_unique<CooldownOverlay>([this]{CommandAction(SkillCooldown);});
    FeatureMenuItem(SkillCooldown).state=skill_enabled_?NSControlStateValueOn:NSControlStateValueOff;
    for(const auto& [id,tab]:tabs_) ConfigureCooldown(id);
    RefreshCooldown();++skill_tick_;if(skill_enabled_) CooldownTick(skill_tick_);
  }
#ifdef STARRYFISH_SHELL_SMOKE
  CefRefPtr<CefDictionaryValue> CaptureFixtureCall(const std::string& method,bool rolling=false) {
    auto arguments=CefDictionaryValue::Create();
    if(rolling) arguments->SetString("mode","rolling");
    if(method!="gbf_capture_start") arguments->SetString("capture_id",smoke_capture_id_);
    auto command=CefDictionaryValue::Create();command->SetString("method",method);command->SetDictionary("arguments",arguments);
    auto value=CefValue::Create();value->SetDictionary(command);
    const auto reply=CefParseJSON(CaptureRequest(getpid(),CefWriteJSON(value,JSON_WRITER_DEFAULT)),JSON_PARSER_RFC);
    auto result=reply && reply->GetType()==VTYPE_DICTIONARY?reply->GetDictionary()->GetDictionary("result"):nullptr;
    if(!result) throw std::runtime_error("synthetic capture IPC failed");
    if(method=="gbf_capture_start") smoke_capture_id_=result->GetString("capture_id");
    for(const auto& [id,tab]:tabs_) ConfigureCooldown(id);
    return result->Copy(false);
  }
  size_t CaptureFixtureBodies() {
    const auto page=CaptureFixtureCall("gbf_capture_read");const auto records=page->GetList("records");size_t count=0;
    for(size_t i=0;records && i<records->GetSize();++i) if(records->GetDictionary(i)->GetString("kind")=="response_body") ++count;
    return count;
  }
  void CaptureFixtureFetch(int id) {
    auto frame=tabs_.at(id).browser->GetMainFrame();
    frame->ExecuteJavaScript("fetch('/rest/raid/start.json?token=synthetic-secret',{method:'POST',headers:{'Content-Type':'application/json','Authorization':'synthetic-secret'},body:JSON.stringify({damage:42,token:'synthetic-secret'})}).then(r=>r.json())",frame->GetURL(),0);
  }
  void ProbeExportLink(int id,int attempts) {
    if(closing_ || smoke_display_checks_.count("download_blob_fixture"))return;
    const auto found=tabs_.find(id);if(found==tabs_.end() || found->second.closing || !found->second.browser)return;
    const auto frame=found->second.browser->GetMainFrame();
    if(frame->GetURL().ToString().substr(0,frame->GetURL().ToString().find('#'))!=proxy_url_)return;
    smoke_display_sources_["download_blob_fixture"]=id;
    frame->ExecuteJavaScript("if(document.elementFromPoint(140,120)===document.getElementById('__sfSyntheticExport') && document.getElementById('__sfSyntheticExport'))console.info('SF_DISPLAY download_blob_fixture=1');"+
        std::string(attempts>=20?"else console.info('SF_DISPLAY download_blob_fixture=0');":""),frame->GetURL(),0);
    if(attempts<20)CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,int id,int attempts){self->ProbeExportLink(id,attempts);},CefRefPtr<Shell>(this),id,attempts+1),50);
  }
  void ProbeDisplay(int id,const std::string& key,const std::string& expression) {
    smoke_display_sources_[key]=id;
    auto frame=tabs_.at(id).browser->GetMainFrame();
    frame->ExecuteJavaScript("try {console.info('SF_DISPLAY "+key+"='+(Boolean("+expression+")?1:0));}catch(e){console.info('SF_DISPLAY "+key+"=0');}",frame->GetURL(),0);
  }
#endif
  void ApplyDisplay(int id) {
    const auto found=tabs_.find(id);
    if(closing_ || found==tabs_.end() || found->second.closing || found->second.controller || !found->second.browser) return;
    auto frame=found->second.browser->GetMainFrame();const auto url=frame->GetURL().ToString();
    if(!gbrowser::IsGbfPageUrl(url) || gbrowser::IsGbfLoginUrl(url)) return;
    // Original scripts recheck the actual top-level origin when execution runs.
    frame->ExecuteJavaScript(starryfish::browser::LoadingDisplayScript(hide_loading_),url,0);
    frame->ExecuteJavaScript(std::string(kGameRoleScript)+(found->second.secondary?(hide_secondary_menu_?"(true,true);":"(true,false);"):"(false,false);"),url,0);
  }
  void ToggleLoadingDisplay() {
    const bool next=!hide_loading_;
    try { display_settings_.Save(next?"SF-MAC-DISPLAY-1\n1\n":"SF-MAC-DISPLAY-1\n0\n"); }
    catch (...) { if(options_.smoke) exit_code=2;else Alert(@"显示设置未能确认保存。请重新启动后检查。");return; }
    hide_loading_=next;FeatureMenuItem(HideLoading).state=next?NSControlStateValueOn:NSControlStateValueOff;
    for(const auto& [id,tab]:tabs_) ApplyDisplay(id);
  }
  bool SaveCrop(bool moba,bool menu,int width) {
    try {crop_settings_.Save("SF-MAC-CROP-2\n"+std::string(moba?"1":"0")+" "+(menu?"1":"0")+" "+std::to_string(width)+"\n");return true;}
    catch(...) {if(options_.smoke) exit_code=2;else Alert(@"裁切设置未能确认保存，请重新启动后检查。");return false;}
  }
  void GameGeometry(int id,GameUi::Geometry geometry) {
    auto found=tabs_.find(id);if(closing_ || found==tabs_.end() || found->second.closing || !found->second.view) return;
    auto& tab=found->second;
    const double scale=geometry.width?static_cast<double>(tab.view->GetBounds().width)/geometry.width:0;
    const int moba=std::clamp(static_cast<int>(std::lround(geometry.moba*scale)),0,4096);
    if(tab.moba_pixels!=moba) {tab.moba_pixels=moba;PositionTabs();}
    if(tab.secondary && geometry.menu>0) UpdateSecondaryMenu(hide_secondary_menu_,std::clamp(static_cast<int>(std::lround(geometry.menu*scale)),0,8192),false);
  }
  void UpdateSecondaryMenu(bool hidden,int width,bool explicit_change) {
    if(!window_ || closing_ || (hidden==hide_secondary_menu_ && width==secondary_menu_width_)) return;
    if(window_->IsMaximized() || window_->IsFullscreen()) {if(explicit_change && !options_.smoke) Alert(@"请先还原窗口，再调整副窗菜单。");return;}
    const auto outer=window_->GetBoundsInScreen(),primary=GameBounds(false),work=window_->GetDisplay()->GetWorkArea();
    const int next=dual_ && hidden?std::clamp(width,0,std::max(0,primary.width-160)):0;
    const int delta=MenuCut(primary.width)-next;
    const auto place=gbrowser::panes::PrimaryAnchoredResize({outer.x,outer.y,outer.width,outer.height},delta,delta,
        {work.x,work.y,work.width,work.height},640);
    if(!place) {if(explicit_change && !options_.smoke) Alert(@"当前屏幕工作区宽度不足，无法调整副窗菜单。");return;}
    if(explicit_change && !SaveCrop(hide_moba_,hidden,width)) return;
    hide_secondary_menu_=hidden;secondary_menu_width_=width;
    FeatureMenuItem(HideSecondaryMenu).state=hidden?NSControlStateValueOn:NSControlStateValueOff;
    if(delta) window_->SetBounds(CefRect(place->x,place->y,place->width,place->height));
    ApplyDisplay(secondary_id_);PositionTabs();
  }
  void ToggleMoba() {
    auto current=Current();if(!window_ || !current || current->closing || !current->moba_pixels) {
      if(!options_.smoke) Alert(@"当前游戏页面的 Moba 左栏尚未就绪。");return;
    }
    if(window_->IsMaximized() || window_->IsFullscreen()) {if(!options_.smoke) Alert(@"请先还原窗口，再调整 Moba 左栏。");return;}
    const int change=hide_moba_?current->moba_pixels:-current->moba_pixels;
    const auto old=window_->GetBoundsInScreen(),work=window_->GetDisplay()->GetWorkArea();
    const int previous=GameBounds(false).width,game=previous+change;
    const int width=old.width+change*(dual_?2:1)+MenuCut(previous)-MenuCut(game);
    if(game<160 || width<640 || old.x+width>work.x+work.width) {if(!options_.smoke) Alert(@"窗口空间不足，Moba 左栏设置保持不变。");return;}
    if(!SaveCrop(!hide_moba_,hide_secondary_menu_,secondary_menu_width_)) return;
    hide_moba_=!hide_moba_;game_width_=game;FeatureMenuItem(HideMoba).state=hide_moba_?NSControlStateValueOn:NSControlStateValueOff;
    window_->SetBounds(CefRect(old.x,old.y,width,old.height));PositionTabs();SavePanes();
  }
  void SavePanes() {
    try { pane_settings_.Save("SF-MAC-PANES-1\n"+std::string(dual_?"1":"0")+" "+std::to_string(game_width_)+"\n"); }
    catch (...) { if(options_.smoke) exit_code=2;else Alert(@"双窗设置保存失败，已有资料已保留。请重新启动后检查。"); }
  }
  void EnsureSecondary() {
    if(!target_attempted_ && !target_valid_ && (!helper_origins_[0].empty() || !helper_origins_[1].empty()) && HelperGameCurrent()){RequestHelperTarget();return;}
    if(closing_ || !dual_ || !secondary_pending_ || secondary_id_ || !window_ || !tabs_.count(1) || !tabs_.at(1).browser) return;
    // A committed URL can still become an error page. Restore only after the
    // primary document succeeded; same-document navigation keeps that result.
    if(!primary_document_ready_ || tabs_.at(1).browser->IsLoading())return;
    const auto source=secondary_source_.empty()?tabs_.at(1).browser->GetMainFrame()->GetURL().ToString():secondary_source_;
    if(!GameRoute(source)) return;
    const int id=++next_id_;secondary_id_=id;secondary_pending_=false;
#ifdef STARRYFISH_SHELL_SMOKE
    if(options_.dual_fixture){++dual_created_;dual_created_early_|=!tabs_.at(1).completed_loads || tabs_.at(1).browser->IsLoading();}
#endif
    tabs_.emplace(id,Tab{id,false,false,false,source,"副游戏窗口",nullptr,nullptr,nullptr});
    auto& tab=tabs_.at(id);tab.secondary=true;tab.zoom_desired=tabs_.at(1).zoom_desired;
    tab.view=CefBrowserView::CreateBrowserView(new PageClient(this,id),source,CefBrowserSettings(),nullptr,CefRequestContext::GetGlobalContext(),new BrowserDelegate(this));
    CefWindow::CreateTopLevelWindow(new TabWindow(this,id,tab.view));PositionTabs();ShowTabs();
    tabs_.at(1).view->RequestFocus();
  }
  void ToggleDual() {
    if(!window_ || window_->IsMaximized() || window_->IsFullscreen()) { if(!options_.smoke) Alert(@"请先还原窗口，再切换双窗。");return; }
    const auto old=window_->GetBoundsInScreen(),area=GameBounds(false),left=GameBounds(true),work=window_->GetDisplay()->GetWorkArea();
    const int change=dual_?-(left.width+6):area.width-(hide_secondary_menu_?gbrowser::panes::MenuCut(area.width,secondary_menu_width_):0)+6;
    const auto place=gbrowser::panes::PrimaryAnchoredResize({old.x,old.y,old.width,old.height},change,change,
        {work.x,work.y,work.width,work.height},640);
    if(!place) { if(!options_.smoke) Alert(@"当前屏幕工作区宽度不足，请先缩小窗口再切换双窗。");return; }
    if(!dual_) {
      game_width_=area.width;secondary_source_.clear();
      auto current=Current();if(current && current->browser) {
        const auto url=current->browser->GetMainFrame()->GetURL().ToString();
        if(GameRoute(url)) {secondary_source_=url;if(selected_!=1) tabs_.at(1).browser->GetMainFrame()->LoadURL(url);}
      }
      Select(1);dual_=true;secondary_pending_=true;
    } else {
      dual_=false;secondary_pending_=false;pointer_game_=command_view_=selected_;secondary_source_.clear();
      const auto found=tabs_.find(secondary_id_);
      if(found!=tabs_.end() && found->second.secondary) {found->second.closing=true;UpdateCacheView(found->second);if(found->second.browser) found->second.browser->GetHost()->CloseBrowser(true);}
    }
    PaintButton(controls_.at(DualGame));
    window_->SetBounds(CefRect(place->x,place->y,place->width,place->height));
    PositionTabs();ShowTabs();EnsureSecondary();SavePanes();SaveSettings();
  }
  void CopyToSecondary() {
    const auto secondary=tabs_.find(secondary_id_);auto primary=Current();
    if(!dual_ || !primary || primary->controller || !primary->browser || secondary==tabs_.end() ||
        !secondary->second.secondary || secondary->second.closing || !secondary->second.browser) return;
    const auto source=primary->browser->GetMainFrame()->GetURL().ToString();
    if(!GameRoute(source)) return;
    auto browser=secondary->second.browser;
    const auto destination=browser->GetMainFrame()->GetURL().ToString();
    auto plan=gbrowser::PlanGameCopy<char>(source,destination);
#ifdef STARRYFISH_SHELL_SMOKE
    if(options_.smoke && source.rfind(options_.home+"#",0)==0) plan=source==destination?gbrowser::GameCopy::Reload:gbrowser::GameCopy::Navigate;
#endif
    if(plan==gbrowser::GameCopy::Reload) browser->Reload();
    else if(plan==gbrowser::GameCopy::Navigate) browser->GetMainFrame()->LoadURL(source);
  }
  void ProxyEvent(ProxyController::Event event) {
    UpdateCacheNetwork();
    if(closing_) return;
    if(proxy_ && proxy_->ready())controller_crashed_=false;
    if(event==ProxyController::Event::Applied) {
      for(int id:{selected_,dual_?secondary_id_:0}) {
      const auto found=tabs_.find(id);auto tab=found==tabs_.end()?nullptr:&found->second;
      if(popups_.empty() && tab && !tab->controller && !tab->closing && tab->browser) {
        const auto url=tab->browser->GetMainFrame()->GetURL().ToString();
        if(gbrowser::IsBrowserNetworkUrl(url) && !gbrowser::IsGbfLoginUrl(url)) { ++proxy_reloads_;tab->browser->Reload(); }
      }
      }
    }
    if(!target_valid_ && !target_attempted_)RequestHelperTarget();
    if(options_.smoke) return;
    if(event==ProxyController::Event::MenuReady || event==ProxyController::Event::MenuUnavailable) {
      CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,bool success) {
        if(self->closing_) return;
        if(success) self->ShowProxyMenu(); else Alert(@"情景模式列表未能读取，请在 ZeroOmega 设置中核对。");
      },CefRefPtr<Shell>(this),event==ProxyController::Event::MenuReady));
    }
  }
  void ShowProxyMenu() {
    if(!proxy_ || !proxy_->ready() || !proxy_->menu()) return;
    proxy_names_=proxy_->menu()->names;
    NSMenu* menu=[[[NSMenu alloc] initWithTitle:@"代理情景模式"] autorelease];
    for(size_t i=0;i<proxy_names_.size();++i) {
      const auto& name=proxy_names_[i];
      NSString* label=name=="direct"?@"直连":[NSString stringWithUTF8String:name.c_str()];
      auto item=MenuItem(label,static_cast<Command>(200+i));
      item.state=name==proxy_->menu()->current?NSControlStateValueOn:NSControlStateValueOff;
      [menu addItem:item];
    }
    [menu addItem:[NSMenuItem separatorItem]];[menu addItem:MenuItem(@"ZeroOmega 设置",ProxySettings)];
    const auto bounds=controls_.at(ProxyMenu)->GetBoundsInScreen();
    [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(bounds.x,NSMaxY([NSScreen screens].firstObject.frame)-bounds.y-bounds.height) inView:nil];
  }
  void LayoutIconTabs() {
    if(positioning_icons_ || !window_ || !tabs_bar_ || !add_overlay_) return;
    positioning_icons_=true;
    const auto size=tabs_bar_->GetSize();
    // Overlay bounds use the native window origin, including its title bar.
    const auto strip=tabs_bar_->GetBoundsInScreen(), frame=window_->GetBoundsInScreen();
    const CefPoint origin(strip.x-frame.x+6,strip.y-frame.y);
    const size_t count=std::count_if(tabs_.begin(),tabs_.end(),[](const auto& item){return bool(item.second.button);});
    const int room=std::max(0,size.width-48);
    const gbrowser::icon_tabs::Layout layout(room,size.height,count);
    size_t position=0;
    for(auto& [id,tab]:tabs_) if(tab.overlay) {
      const auto r=layout.Item(position++);
      tab.overlay->SetBounds(CefRect(origin.x+r.x,origin.y+r.y,r.width,r.height));
      tab.overlay->SetVisible(r.width>0 && r.height>0);
    }
    const int used=std::min(room,gbrowser::icon_tabs::PreferredWidth(count,32,4));
    add_overlay_->SetBounds(CefRect(origin.x+used+4,origin.y+(size.height-28)/2,32,28));
    add_overlay_->SetVisible(size.width>=44 && size.height>=28);
    positioning_icons_=false;
  }
  void ConfigureLayout() {
    CefBoxLayoutSettings top; top.horizontal=!alternate_;
    auto header_layout=header_->SetToBoxLayout(top);
    header_->ReorderChildView(alternate_?tabs_bar_:toolbar_,0);
    if(!alternate_){header_layout->SetFlexForView(toolbar_,1);header_layout->SetFlexForView(tabs_bar_,1);}
    CefBoxLayoutSettings row; row.horizontal=true;
    body_->SetToBoxLayout(row)->SetFlexForView(contents_,1);
    CefBoxLayoutSettings rail; rail.horizontal=false; rail.between_child_spacing=4;
    rail.inside_border_insets=CefInsets(8,6,8,6);
    functions_->SetToBoxLayout(rail)->SetFlexForView(rail_space_,1);
    for(const auto& tool:kGameTools) {
      auto button=controls_.at(tool.command);
      auto parent=button->GetParentView()->AsPanel();
      auto destination=alternate_?toolbar_:functions_;
      if(parent!=destination) { parent->RemoveChildView(button); destination->AddChildView(button); }
      SetToolLabel(tool,!alternate_ || tool.command==TarouHelper || tool.command==ArcarumHelper);
      PaintButton(button);
    }
    if(!alternate_)functions_->ReorderChildView(rail_space_,static_cast<int>(std::size(kGameTools))-2);
    functions_->SetVisible(!alternate_);
    window_->Layout(); PositionTabs(); LayoutIconTabs();
  }
  CefRefPtr<CefLabelButton> Button(CefRefPtr<CefPanel> parent, const std::string& text, int id, const std::string& tooltip) {
    auto button=CefLabelButton::CreateLabelButton(static_cast<CefButtonDelegate*>(this),text);
    button->SetID(id); button->SetTooltipText(tooltip); button->SetAccessibleName(tooltip);
    button->SetFontList(".AppleSystemUIFont, PingFang SC, 12px");button->SetInsets(CefInsets(0,2,0,2));
    button->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
    button->SetEnabledTextColors(Colors().ink);button->SetTextColor(CEF_BUTTON_STATE_DISABLED,Colors().muted);
    if(parent) parent->AddChildView(button);
    PaintButton(button);
    if(id<1000) controls_[id]=button; return button;
  }
  const ChromeColors& Colors() const {return dark_?kDarkChrome:kLightChrome;}
  void PaintButton(CefRefPtr<CefButton> button) {
    const int id=button->GetID();
    if(!id)return;
    const auto& colors=Colors();
    const bool selected=(id>=1000 && id-1000==selected_) || (id==DualGame && dual_) ||
        (id==TarouHelper && helpers_[0].visible) || (id==ArcarumHelper && helpers_[1].visible);
    auto parent=button->GetParentView();
    const bool rail=(id>=400 && id<1000) || (parent && functions_ && functions_->IsSame(parent));
    const auto state=button->GetState();
    button->SetBackgroundColor(selected || state==CEF_BUTTON_STATE_PRESSED?colors.selected:
        state==CEF_BUTTON_STATE_HOVERED?colors.hover:rail?colors.rail:colors.toolbar);
  }
  void SetToolLabel(const ChromeTool& tool,bool show_label) {
    auto button=controls_.at(tool.command);
    button->SetText(show_label || !button->GetImage(CEF_BUTTON_STATE_NORMAL)?tool.label:"");
    button->SetAccessibleName(tool.help);
  }
  void SetTabIcon(Tab& tab,CefRefPtr<CefImage> image) {
    if(!image)image=tab.fixed?pinned_symbol_:page_symbol_;
    tab.button->SetImage(CEF_BUTTON_STATE_NORMAL,image);
    tab.button->SetText(image?"":tab.fixed?"★":"○");
  }
  Tab* Current() { auto found=tabs_.find(selected_); return found==tabs_.end()?nullptr:&found->second; }
  void AddTab(const std::string& url, bool fixed, bool controller=false,bool downloads=false) {
    if(closing_ || std::count_if(tabs_.begin(),tabs_.end(),[](const auto& entry){return bool(entry.second.button);})>=16) return;
    if(controller) for(const auto& [id, tab]:tabs_) if(tab.button && tab.controller && !tab.closing) { Select(id); return; }
    const int id=++next_id_; tabs_.emplace(id,Tab{id,fixed,false,controller,url,"新标签",nullptr,nullptr,nullptr});
    auto& tab=tabs_.at(id);tab.downloads=downloads;
    tab.button=Button(nullptr,"○",1000+id,fixed?"固定 GBF 主标签":"网页");SetTabIcon(tab,nullptr);
    tab.overlay=window_->AddOverlayView(tab.button,CEF_DOCKING_MODE_CUSTOM,true);
    tab.view=CefBrowserView::CreateBrowserView(new PageClient(this,id),url,CefBrowserSettings(),nullptr,CefRequestContext::GetGlobalContext(),new BrowserDelegate(this));
    CefWindow::CreateTopLevelWindow(new TabWindow(this,id,tab.view)); Select(id);
  }
  void Select(int id) {
    game_keys_.Cancel();
    auto found=tabs_.find(id); if(found==tabs_.end()||found->second.closing) return;
    if(!found->second.button) return;
    selected_=id;pointer_game_=command_view_=id;
    PositionTabs();ShowTabs();
    for(auto& [key,tab]:tabs_)if(tab.button)PaintButton(tab.button);
    UpdateChrome(true); if(found->second.view) found->second.view->RequestFocus(); if(window_) { window_->Layout(); LayoutIconTabs(); }
  }
  void PaintNativeFrame() {
    auto native=NativeWindow(window_);
    native.appearance=[NSAppearance appearanceNamed:dark_?NSAppearanceNameDarkAqua:NSAppearanceNameAqua];
    native.titlebarAppearsTransparent=YES;
    native.backgroundColor=ChromeColor(Colors().toolbar);
  }
  void OnThemeColorsChanged(CefRefPtr<CefWindow> window,bool) override {
    const auto& colors=Colors();
    window->SetThemeColor(CEF_ColorFocusableBorderFocused,colors.accent);
    window->SetThemeColor(CEF_ColorTextfieldOutline,colors.divider);
    window->SetThemeColor(CEF_ColorTextfieldForeground,colors.ink);
    window->SetThemeColor(CEF_ColorTextfieldBackground,colors.field);
    window->SetThemeColor(CEF_ColorTextfieldForegroundPlaceholder,colors.muted);
    window->SetThemeColor(CEF_ColorTextfieldSelectionForeground,colors.ink);
    window->SetThemeColor(CEF_ColorTextfieldSelectionBackground,colors.selected);
  }
  void OnThemeChanged(CefRefPtr<CefView> view) override {
    if(auto button=view->AsButton()) {
      if(auto label=button->AsLabelButton()) {
        label->SetEnabledTextColors(Colors().ink);
        label->SetTextColor(CEF_BUTTON_STATE_DISABLED,button->GetID()?Colors().muted:Colors().ink);
      }
      PaintButton(button);return;
    }
    if(view->GetID()==107 || view->GetID()==108){view->SetBackgroundColor(Colors().rail);return;}
    // CEF resets custom view backgrounds before this children-first callback.
    if(view->GetID()!=100 || !address_ || !rail_space_)return;
    const auto& colors=Colors();
    for(CefRefPtr<CefPanel> panel:{CefRefPtr<CefPanel>(window_),toolbar_,tabs_bar_,header_})panel->SetBackgroundColor(colors.toolbar);
    for(auto panel:{body_,functions_,rail_space_})panel->SetBackgroundColor(colors.rail);
    contents_->SetBackgroundColor(colors.divider);
    address_->SetBackgroundColor(colors.field);
  }
  void ApplyTheme() {
    const auto& colors=Colors();
    PaintNativeFrame();
    OnThemeColorsChanged(window_,false);
    window_->ThemeChanged();
    for(auto& [id,button]:controls_) {button->SetEnabledTextColors(colors.ink);button->SetTextColor(CEF_BUTTON_STATE_DISABLED,colors.muted);PaintButton(button);}
    for(const auto& tool:kNavigationTools) {
      auto button=controls_.at(tool.command);
      button->SetImage(CEF_BUTTON_STATE_NORMAL,ChromeSymbol(tool.symbol,colors.ink));
      button->SetImage(CEF_BUTTON_STATE_DISABLED,ChromeSymbol(tool.symbol,colors.muted));
      SetToolLabel(tool,false);
    }
    for(const auto& tool:kGameTools) {
      const bool helper=tool.command==TarouHelper || tool.command==ArcarumHelper;
      controls_.at(tool.command)->SetImage(CEF_BUTTON_STATE_NORMAL,ChromeSymbol(tool.symbol,helper?colors.accent:colors.ink));
      SetToolLabel(tool,!alternate_ || helper);
    }
    auto plus=ChromeSymbol(@"plus",colors.muted);add_->SetImage(CEF_BUTTON_STATE_NORMAL,plus);add_->SetText(plus?"":"+");
    pinned_symbol_=ChromeSymbol(@"star.fill",colors.accent);page_symbol_=ChromeSymbol(@"globe",colors.muted);
    for(auto& [id,tab]:tabs_)if(tab.button){if(!tab.has_icon)SetTabIcon(tab,nullptr);PaintButton(tab.button);}
    for(auto& pane:helpers_){if(pane.header)pane.header->SetBackgroundColor(colors.rail);if(pane.status)pane.status->SetTextColor(CEF_BUTTON_STATE_DISABLED,colors.ink);}
    CefRequestContext::GetGlobalContext()->SetChromeColorScheme(dark_?CEF_COLOR_VARIANT_DARK:CEF_COLOR_VARIANT_LIGHT,0);
    if(selected_) Select(selected_);
  }
  void SaveSettings() {
    if(!SaveCrop(hide_moba_,hide_secondary_menu_,secondary_menu_width_)) return;
    try { settings_.Save("SF-MAC-WINDOW-1\n"+std::to_string(width_)+" "+std::to_string(height_)+" "+(dark_?"1":"0")+" "+(alternate_?"1":"0")+"\n"); }
    catch (...) { if(options_.smoke) exit_code=2; else Alert(@"设置保存失败，已有资料已保留。请重新启动后检查。"); }
  }
  bool ModelReady() const {
    if (options_.smoke || !window_ || closing_ || login_client_ || helper_installing_ ||
        selected_ != 1 || dual_ || !helpers_[0].visible || helpers_[0].floating ||
        !WindowSource(0) || NSApp.modalWindow || !popups_.empty() ||
        !primary_document_ready_ || primary_document_failed_) return false;
    auto native = NativeWindow(window_);
    return native && native.visible && !native.miniaturized && !native.attachedSheet &&
        !(native.styleMask & NSWindowStyleMaskFullScreen);
  }
  void StopModel() {
    if (!model_) return;
    ++model_generation_;
    model_->Stop();
    model_ = nullptr;
    FeatureMenuItem(ModelControl).state = NSControlStateValueOff;
  }
  void PollModel(uint64_t generation) {
    if (!model_ || generation != model_generation_) return;
    try {
      auto held = model_;
      if (!held->Poll()) { StopModel(); return; }
      if (!model_ || generation != model_generation_) return;
      if (!CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<Shell> self, uint64_t token) {
        self->PollModel(token);
      }, CefRefPtr<Shell>(this), generation), 10)) StopModel();
    } catch (...) { StopModel(); }
  }
  void ToggleModel() {
    if (model_) { StopModel(); return; }
    if (!ModelReady()) { Alert(@"请打开主游戏标签，切换为单游戏窗并停靠太郎面板，等待页面就绪。"); return; }
    auto dialog = [[[NSAlert alloc] init] autorelease];
    dialog.messageText = @"允许本机模型读取画面和操作主游戏窗？";
    dialog.informativeText = @"开启期间，同一系统用户下的程序可以读取游戏与太郎画面，点击、长按或刷新主游戏。仅本次有效，切换页面或关闭开关后停止。";
    [dialog addButtonWithTitle:@"仅本次允许"]; [dialog addButtonWithTitle:@"取消"];
    if ([dialog runModal] != NSAlertFirstButtonReturn || !ModelReady()) return;
    try {
      const int helper = helpers_[0].id;
      const auto game_epoch = tabs_.at(1).navigation_epoch;
      const auto helper_epoch = tabs_.at(helper).navigation_epoch;
      const auto generation = ++model_generation_;
      model_ = new cef::ModelView(tabs_.at(1).browser, tabs_.at(helper).browser,
          [this, generation, helper, game_epoch, helper_epoch] {
        return generation == model_generation_ && ModelReady() && helpers_[0].id == helper &&
               tabs_.at(1).navigation_epoch == game_epoch && tabs_.at(helper).navigation_epoch == helper_epoch;
      });
      if (!model_->Start()) throw StorageFailure();
      FeatureMenuItem(ModelControl).state = NSControlStateValueOn;
      PollModel(generation);
    } catch (...) { StopModel(); Alert(@"模型视口未能启动，已恢复普通模式。"); }
  }
  void MigrateProfile(bool importing) {
    auto available = [this] {
      return !closing_ && !options_.smoke && !helper_installing_ && !login_client_ &&
             switch_profile_.empty() && proxy_ && !proxy_->busy();
    };
    if (!available()) { Alert(@"请在资料启动和当前操作完成后重试。"); return; }
    try {
      if (!importing && (!key_settings_ || !skill_settings_ || !options_.scripts.state))
        throw StorageFailure();
      ProfileSettings state;
      state.window.width = width_; state.window.height = height_;
      state.panes.moba_visible = !hide_moba_; state.panes.dual = dual_;
      state.panes.tarou = helpers_[0].visible; state.panes.tarou_detached = helpers_[0].floating;
      state.panes.tarou_width = helpers_[0].width; state.panes.game_width = game_width_;
      state.panes.arcarum = helpers_[1].visible; state.arcarum_floating = helpers_[1].floating;
      state.arcarum_width = helpers_[1].width;
      state.panes.secondary_menu_hidden = hide_secondary_menu_;
      state.panes.secondary_menu_width = secondary_menu_width_;
      state.dark = dark_; state.alternate = alternate_; state.hide_loading = hide_loading_;
      state.cache = cache_enabled_; state.skill = skill_enabled_; state.scripts = options_.scripts.enabled;
      state.keys = bindings_; state.proxy = proxy_->preference();
      HelperIds helpers;
      for (size_t i=0; i<helpers.size(); ++i)
        if (!helper_origins_[i].empty()) helpers[i] = helper_origins_[i].substr(19);
      if (!importing) {
        auto choose = [[[NSAlert alloc] init] autorelease];
        choose.messageText = @"选择导出范围";
        choose.informativeText = @"含组件的导出需要先关闭浏览器，随后选择文件并设置密码。导出或取消后将自动重新打开。仅导出宿主设置无需重启。";
        [choose addButtonWithTitle:@"含组件和书签"]; [choose addButtonWithTitle:@"仅宿主设置"];
        [choose addButtonWithTitle:@"取消"];
        const auto choice = [choose runModal];
        if (!available()) return;
        if (choice == NSAlertFirstButtonReturn) {
          const auto& selected = options_.profiles->selected();
          for (const auto& item : options_.profiles->profiles()) if (item.id==selected) {
            pending_export_ = std::make_shared<ExportRequest>(ExportRequest{
                selected,helpers,EncodeProfile(item.name,state)});
            CloseAll(false);
            return;
          }
          throw StorageFailure();
        }
        if (choice != NSAlertSecondButtonReturn) return;
      }
      auto result = TransferDialog(*options_.profiles, state, importing, available, helpers);
      if (!result.completed || closing_) return;
      if (!importing) { Alert(@"加密资料已保存。请将迁移密码单独保管。"); return; }
      auto dialog = [[[NSAlert alloc] init] autorelease];
      dialog.messageText = @"新资料已通过校验";
      dialog.informativeText = @"原资料已保留。可以立即重启切换，或稍后从资料管理中切换。新资料需重新登录。";
      [dialog addButtonWithTitle:@"重启并切换"]; [dialog addButtonWithTitle:@"稍后"];
      if ([dialog runModal] == NSAlertFirstButtonReturn && available()) {
        switch_profile_ = result.created;
        CloseAll(false);
      }
    } catch (...) {
      Alert(importing ? @"导入未完成。请检查密码、文件和新资料名称。若缺少源资料中的助手，请先安装或取消恢复组件配置。原资料未改动。" :
                        @"导出未完成。请检查设置、密码及保存位置，选择尚不存在的本地文件。");
    }
  }
  void ManageProfiles() {
    if(options_.smoke) return;
    NSAlert* alert = [[[NSAlert alloc] init] autorelease];
    alert.window.appearance = NativeWindow(window_).effectiveAppearance;
    alert.messageText = @"资料管理";
    alert.informativeText = @"切换资料会重新启动 StarryFish。移入回收站的资料保留登录状态，可在这里恢复。";
    auto form = [[[StarryFishProfileForm alloc] init] autorelease];
    form->profiles = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
    form->actions = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
    form->name = [NSTextField textFieldWithString:@""];
    const auto entries=options_.profiles->profiles();
    for (const auto& entry : entries) {
      const bool current = entry.id == options_.profiles->selected();
      NSString* title = [NSString stringWithUTF8String:entry.name.c_str()];
      if (current) title = [title stringByAppendingString:@"（当前）"];
      if (entry.retired) title = [title stringByAppendingString:@"（回收站）"];
      NSMenuItem* item = [form->profiles.menu addItemWithTitle:title action:nil keyEquivalent:@""];
      item.tag = entry.retired ? RetiredProfile : current ? CurrentProfile : AvailableProfile;
      if (current) [form->profiles selectItem:item];
    }
    [form->actions addItemsWithTitles:@[@"切换资料", @"创建资料", @"重命名", @"移入回收站"]];
    for (NSPopUpButton* picker in @[form->profiles, form->actions]) {
      picker.target = form;
      picker.action = @selector(update:);
    }
    form->name.delegate = form;
    form->profiles.accessibilityLabel = @"资料";
    form->actions.accessibilityLabel = @"操作";
    form->name.accessibilityLabel = @"新名称";
    NSGridView* grid = [NSGridView gridViewWithViews:@[
      @[[NSTextField labelWithString:@"资料"], form->profiles],
      @[[NSTextField labelWithString:@"操作"], form->actions],
      @[[NSTextField labelWithString:@"新名称"], form->name]
    ]];
    [grid columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
    [grid columnAtIndex:1].xPlacement = NSGridCellPlacementFill;
    [grid columnAtIndex:1].width = 226;
    grid.rowSpacing = 8;
    [grid setFrameSize:grid.fittingSize];
    alert.accessoryView = grid;
    form->apply = [alert addButtonWithTitle:@"移入回收站"];
    [alert addButtonWithTitle:@"取消"].keyEquivalent = @"\033";
    [form update:nil];
    if ([alert runModal] != NSAlertFirstButtonReturn) return;
    const auto choice = form->actions.indexOfSelectedItem, index = form->profiles.indexOfSelectedItem;
    if (index < 0 || static_cast<size_t>(index) >= entries.size()) return;
    const auto entry=entries[index];
    try {
      if(choice==SwitchProfile) { if(entry.retired) throw StorageFailure(); if(entry.id!=options_.profiles->selected()) { EnsureBundledExtensionIdentity(*options_.profiles->OpenProfile(entry.id)); switch_profile_=entry.id; CloseAll(false); } }
      if(choice==CreateProfile) options_.profiles->Create([form->name.stringValue UTF8String]);
      if(choice==RenameProfile) options_.profiles->Rename(entry.id,[form->name.stringValue UTF8String]);
      if(choice==RecycleProfile) { if(entry.retired) options_.profiles->Restore(entry.id); else options_.profiles->Retire(entry.id); }
    } catch (...) { Alert(@"操作未完成。请检查名称是否重复、资料是否正在使用；已有文件已保留。"); }
  }
  void FinishHelperInstall(bool success,bool storage_attempted=true,const std::string& description={}) {
    helper_installing_=false;
    if(!success && storage_attempted)helper_storage_failed_=true;
    if(window_)window_->SetTitle("StarryFish — 开发候选" + capture_label_);
#ifdef STARRYFISH_SHELL_SMOKE
    if(options_.helper_fixture && !options_.helpers_installed){const bool prepared=success && options_.components && options_.components->pending();std::cout<<"SHELL helper_install_prepared="<<prepared<<std::endl;if(!prepared)exit_code=1;}
    if(options_.helper_failure_fixture){const bool prepared=success && options_.components && options_.components->pending();std::cout<<"SHELL helper_restore_prepared="<<prepared<<std::endl;if(!prepared)exit_code=1;}
#endif
    if(helper_close_requested_){CloseAll(helper_force_close_);return;}
    if(options_.smoke)return;
    if(!success){Alert(storage_attempted?@"未能确认助手文件准备完成。请重新启动后核对状态；已有助手文件和资料已保留。":@"助手下载未完成或未通过核验。请检查系统网络设置后重试，也可从本地 ZIP 安装。");return;}
    if(options_.components && !options_.components->pending()){
      Alert(description.empty() ? @"已安装所选助手版本，无需重新启动。" : [NSString stringWithUTF8String:description.c_str()]);
      return;
    }
    NSAlert* alert=[[[NSAlert alloc] init] autorelease];alert.messageText=@"助手文件已准备";
    const auto detail=description+(description.empty()?"":"\n\n")+"重新启动后载入新助手。当前窗口关闭前会保留原有助手。";
    alert.informativeText=[NSString stringWithUTF8String:detail.c_str()];
    [alert addButtonWithTitle:@"重新启动"];[alert addButtonWithTitle:@"稍后"];
    if([alert runModal]==NSAlertFirstButtonReturn){helper_restart_=true;CloseAll(false);}
  }
  void PrepareHelpers(const std::array<std::filesystem::path,2>& archives,bool previous=false) {
    if(helper_installing_ || helper_storage_failed_ || !options_.components)return;
    helper_installing_=true;
    try {
      std::thread([self=CefRefPtr<Shell>(this),store=options_.components,archives,previous]{
        bool success=false;try{if(previous)store->PreparePreviousPair();else store->PrepareLocalPair(archives);success=true;}catch(...){}
        CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,bool success){self->FinishHelperInstall(success);},self,success));
      }).detach();
    }catch(...){FinishHelperInstall(false);}
  }
  void RestorePreviousHelpers(){
    if(options_.smoke || helper_installing_)return;
    if(!options_.components || helper_storage_failed_){Alert(@"助手状态未能核实。请重新启动后检查，已有文件保持不变。");return;}
    if(options_.components->pending()){Alert(@"已有一组助手等待下次启动载入，请先重新启动。");return;}
    try{
      const auto versions=options_.components->PreviousVersions();
      if(!versions){Alert(@"没有可核实的上一次助手版本。可从本地 ZIP 安装所需版本。");return;}
      NSAlert* alert=[[[NSAlert alloc] init] autorelease];alert.messageText=@"恢复上一次助手？";
      const auto detail="太郎 "+(*versions)[0]+"\n肉鸽 "+(*versions)[1]+"\n\n恢复两份助手文件，在重新启动后生效。助手设置与浏览器资料保留；当前文件也会保留。";
      alert.informativeText=[NSString stringWithUTF8String:detail.c_str()];[alert addButtonWithTitle:@"准备恢复"];[alert addButtonWithTitle:@"取消"];
      if([alert runModal]==NSAlertFirstButtonReturn)PrepareHelpers({},true);
    }catch(...){helper_storage_failed_=true;Alert(@"上一次助手的身份或内容未通过核验，已有文件保持不变。");}
  }
  void InstallLocalHelpers() {
    if(options_.smoke || helper_installing_)return;
    if(!options_.components || helper_storage_failed_){Alert(@"助手状态未能核实。请重新启动后检查，已有文件保持不变。");return;}
    if(options_.components->pending()){Alert(@"已有一组助手等待下次启动载入，请先重新启动。");return;}
    std::array<std::filesystem::path,2> archives;
    for(size_t index=0;index<2;++index){
      NSOpenPanel* panel=[NSOpenPanel openPanel];panel.title=index==0?@"选择太郎 ZIP":@"选择肉鸽 ZIP";
      panel.message=@"原始 ZIP 会保留；只有两份助手都通过核验后才准备更新。";
      panel.allowedContentTypes=@[UTTypeZIP];panel.canChooseDirectories=NO;panel.canChooseFiles=YES;panel.allowsMultipleSelection=NO;panel.resolvesAliases=NO;
      if([panel runModal]!=NSModalResponseOK || !panel.URL.isFileURL)return;
      archives[index]=panel.URL.fileSystemRepresentation;
    }
    PrepareHelpers(archives);
  }
  void UpdatePreviewMenu() {
    NSMenu* app = [[NSApp.mainMenu itemAtIndex:0] submenu];
    [app itemWithTag:AutoPreview].state = auto_preview_ ? NSControlStateValueOn : NSControlStateValueOff;
  }
  void ToggleAutoPreview() {
    if (options_.smoke || closing_) return;
    if (!update_setting_) { Alert(@"自动更新设置无法读取，原文件已保留。"); return; }
    if (!auto_preview_) {
      if (InstalledPreview().empty()) {
        Alert(@"此开发构建没有预览发布日期。请从「检查版本更新」查看可下载的预览版。");
        return;
      }
      auto prompt = [[[NSAlert alloc] init] autorelease];
      prompt.messageText = @"启动时自动下载 macOS 预览版更新？";
      prompt.informativeText = @"每次启动会向 GitHub 检查新版。仅下载官方 Apple Silicon 预览版，通过校验后再询问是否安装并重启。";
      [prompt addButtonWithTitle:@"开启"]; [prompt addButtonWithTitle:@"取消"];
      if ([prompt runModal] != NSAlertFirstButtonReturn || closing_) return;
    }
    try {
      update_setting_->Save(auto_preview_ ? "MANUAL\n" : "AUTO\n");
      auto_preview_ = !auto_preview_;
      UpdatePreviewMenu();
      if (auto_preview_) CheckPreviewUpdate(true);
    } catch (...) { Alert(@"更新偏好保存失败，请重新启动后检查。"); }
  }
  void CheckPreviewUpdate(bool automatic = false) {
    if (options_.smoke || checking_preview_ || closing_ || helper_installing_) return;
    checking_preview_ = true;
    if (!automatic && window_) window_->SetTitle("StarryFish — 正在检查 macOS 预览版…");
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
      MacPreview latest;
      try { latest = LatestMacPreview(); } catch (...) {}
      dispatch_async(dispatch_get_main_queue(), ^{
        if (active && active->checking_preview_) active->FinishPreviewCheck(latest,automatic);
      });
    });
  }
  void FinishPreviewCheck(const MacPreview& latest, bool automatic) {
    checking_preview_ = false;
    if (closing_ || !window_ || helper_installing_) return;
    if (!automatic) window_->SetTitle("StarryFish — 开发候选" + capture_label_);
    const auto installed = InstalledPreview();
    const bool eligible = CanUpdate(latest);
    if (automatic) {
      if (auto_preview_ && eligible) DownloadUpdate(latest,true);
      return;
    }
    auto dialog = [[[NSAlert alloc] init] autorelease];
    if (latest.stamp.empty()) {
      dialog.messageText = @"未能核实最新的 macOS 预览版";
      dialog.informativeText = @"可以稍后重试，或前往 GitHub 查看发布记录。";
    } else {
      dialog.messageText = installed.empty() ? @"可下载的 macOS 预览版" :
          latest.stamp > installed ? @"发现新版 macOS 预览版" : @"没有更新的 macOS 预览版";
      NSString* detail = eligible ? @"下载并校验完成后，您可以选择是否安装。" :
          installed.empty() ? @"开发构建只能查看发布页。" :
          latest.stamp > installed ? @"当前安装位置或包校验信息不满足自动更新条件，请查看发布页。" : @"";
      dialog.informativeText = [NSString stringWithFormat:@"当前版本 %s（%s）\n最新预览 %s · Apple Silicon\n%@",
          browser::ProductVersion().c_str(), installed.empty() ? "开发构建" : installed.c_str(), latest.stamp.c_str(),detail];
    }
    if (eligible) [dialog addButtonWithTitle:@"下载更新"];
    [dialog addButtonWithTitle:@"查看发布页"];
    [dialog addButtonWithTitle:@"关闭"];
    const auto choice = [dialog runModal];
    if (closing_) return;
    if (eligible && choice == NSAlertFirstButtonReturn) { DownloadUpdate(latest,false); return; }
    const std::string page = latest.page.empty() ? browser::kReleasesUrl : latest.page;
    if (choice == (eligible ? NSAlertSecondButtonReturn : NSAlertFirstButtonReturn) &&
        Allowed(page, false, false)) AddTab(page, false);
  }
  void DownloadUpdate(MacPreview preview, bool automatic) {
    if (checking_preview_ || closing_ || helper_installing_ || !window_) return;
    checking_preview_ = true;
    window_->SetTitle("StarryFish — 正在下载并校验 macOS 更新…");
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY,0), ^{
      std::shared_ptr<PreparedUpdate> update;
      try { update = PrepareUpdate(preview); } catch (...) {}
      dispatch_async(dispatch_get_main_queue(), ^{
        if (active && active->checking_preview_) active->FinishedDownload(update,automatic);
      });
    });
  }
  void FinishedDownload(std::shared_ptr<PreparedUpdate> update, bool automatic) {
    checking_preview_ = false;
    if (closing_ || !window_ || helper_installing_) return;
    window_->SetTitle("StarryFish — 开发候选" + capture_label_);
    if (automatic && (!auto_preview_ || login_client_ || model_ || NSApp.modalWindow)) return;
    if (!update) {
      Alert(@"下载或校验未通过，当前版本已保留。请稍后重试或查看 GitHub 发布页。");
      return;
    }
    auto dialog = [[[NSAlert alloc] init] autorelease];
    dialog.messageText = @"更新已通过校验，是否安装并重新打开？";
    dialog.informativeText = @"窗口正常关闭后才会替换应用。旧版将保留在同一目录的 StarryFish Backup 文件夹内。取消关闭会同时取消安装。";
    [dialog addButtonWithTitle:@"安装并重启"]; [dialog addButtonWithTitle:@"取消"];
    if ([dialog runModal] == NSAlertFirstButtonReturn && !closing_ && !helper_installing_) {
      pending_update_ = std::move(update);
      CloseAll(false);
    }
  }
  void InstallLatestHelpers(bool tarou_only) {
    if (options_.smoke || helper_installing_) return;
    if (!options_.components || helper_storage_failed_) {
      Alert(@"助手状态未能核实。请重新启动后检查，已有文件保持不变。");
      return;
    }
    if (options_.components->pending()) { Alert(@"已有一组助手等待下次启动载入，请先重新启动。"); return; }
    if (tarou_only && options_.helper_sources[0].empty()) { Alert(@"请先安装助手，再检查太郎更新。"); return; }
    if (!tarou_only && !options_.helper_sources[0].empty()) {
      Alert(@"已安装助手。可以单独检查太郎更新，或从本地 ZIP 安装整组助手。");
      return;
    }
    helper_installing_ = true;
    if (window_) window_->SetTitle(tarou_only ? "StarryFish — 正在检查太郎更新…" : "StarryFish — 正在获取助手…");
    try {
      std::thread([self=CefRefPtr<Shell>(this), store=options_.components, tarou_only] {
        bool success = false, storage_attempted = true;
        std::string description;
        try {
          const auto installed = tarou_only ? store->InstalledTarouVersion() : std::string{};
          if (!tarou_only && !store->CurrentPaths()[0].empty()) throw StorageFailure();
          storage_attempted = false;
          const auto downloaded = DownloadLatestHelpers(installed);
          description = downloaded.description;
          if (tarou_only && downloaded.archives[0].empty()) {
            description = "当前太郎版本为 " + installed + "，没有更新的正式版。";
          } else {
            storage_attempted = true;
            if (tarou_only) {
              store->PrepareTarouUpdate(downloaded.archives[0], downloaded.source_record);
              description += "\n肉鸽助手保持原版本。";
            } else {
              store->PrepareArchiveBytes(downloaded.archives, downloaded.source_record);
            }
          }
          success = true;
        } catch (...) {}
        CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<Shell> self, bool success, bool storage, std::string detail) {
          self->FinishHelperInstall(success, storage, detail);
        }, self, success, storage_attempted, std::move(description)));
      }).detach();
    } catch (...) { FinishHelperInstall(false, false); }
  }
  void Smoke(int stage,int attempts) {
    if(!window_) return;
    if(closing_) return;
    bool ready=!tabs_.empty(); for(auto& [id,tab]:tabs_) ready=ready && tab.browser && !tab.browser->IsLoading();
    ready=ready && main_started_ && Current() && (stage>=21 || Current()->controller || Current()->has_icon);
    const bool proxy_wait=((stage==2 || stage==6) && (!proxy_ || !proxy_->ready() || proxy_->busy())) ||
        (stage==6 && tabs_.at(0).completed_loads<=smoke_proxy_loads_) ||
        ((stage==3 || stage==5 || stage==7) && (!proxy_ || !proxy_->menu())) ||
        ((stage==4 || stage==8) && (!proxy_ || proxy_->busy() || !proxy_->verified()));
    const auto secondary_it=tabs_.find(secondary_id_);
    auto secondary=secondary_it==tabs_.end()?nullptr:&secondary_it->second;
    const bool dual_wait=(stage==17 && Current()->browser->GetMainFrame()->GetURL()!=options_.home+"#battle-a") || (stage==9 && (!dual_ || !secondary || !secondary->browser)) ||
        (stage==10 && (!secondary || secondary->completed_loads<=smoke_secondary_loads_)) ||
        (stage==11 && Current()->browser->GetMainFrame()->GetURL()!=options_.home+"#battle-b") ||
        (stage==12 && (!secondary || secondary->browser->GetMainFrame()->GetURL()!=options_.home+"#battle-b")) ||
        (stage==15 && (proxy_->busy() || !proxy_->verified())) || (stage==16 && (secondary_id_ || tabs_.size()!=2)) ||
        ((stage==18 || stage==20) && (!secondary || secondary_id_==smoke_old_secondary_ || secondary_pending_ || !secondary->browser)) ||
        (stage==19 && (secondary_id_ || tabs_.size()!=2));
    bool display_wait=false;
#ifdef STARRYFISH_SHELL_SMOKE
    const std::map<int,std::vector<std::string>> pending_display={
        {22,{"display_primary","display_secondary","builtin_scripts","builtin_storage","builtin_bridge"}},{23,{"display_on_main","display_on_secondary","builtin_shared_storage"}},
        {24,{"display_off_main","display_off_secondary"}},{26,{"display_reload_main","display_reload_secondary","builtin_reload"}},
        {28,{"display_ordinary"}},{30,{"display_origin_guard"}}};
    if(const auto pending=pending_display.find(stage);pending!=pending_display.end())
      for(const auto& key:pending->second) display_wait=display_wait || !smoke_display_checks_.count(key);
    if(stage==21 || stage==25) display_wait=display_wait || Current()->browser->GetMainFrame()->GetURL()!=kDisplayFixtureUrl ||
        !secondary || !secondary->browser || secondary->browser->GetMainFrame()->GetURL()!=kDisplayFixtureUrl;
    if(stage==25) display_wait=display_wait || Current()->completed_loads<=smoke_display_main_loads_ ||
        !secondary || secondary->completed_loads<=smoke_display_secondary_loads_;
    if(stage==27 || stage==29) display_wait=display_wait || Current()->fixed || Current()->browser->GetMainFrame()->GetURL()!=
        (stage==27?std::string(kDisplayFixtureUrl):options_.home);
    if(stage==29)display_wait=display_wait || !Current()->zoom_ready;
    if(stage==31) display_wait=Current()->browser->GetMainFrame()->GetURL()!=kCooldownMainUrl ||
        !secondary || !secondary->browser || secondary->browser->GetMainFrame()->GetURL()!=kCooldownSecondaryUrl;
    if(stage==32 || stage==35) display_wait=!Current()->cooldown || !Current()->cooldown->ready() ||
        !secondary || !secondary->cooldown || !secondary->cooldown->ready();
    if(stage==33) display_wait=!Current()->cooldown || Current()->cooldown->completions()<1 ||
        !secondary || !secondary->cooldown || secondary->cooldown->completions()<1;
    if(stage==34) display_wait=Current()->browser->GetMainFrame()->GetURL()!=kCooldownNextUrl;
    if(stage==36) display_wait=secondary_id_!=0;
    if(stage==38) display_wait=CaptureFixtureBodies()<2;
    if(stage==39) display_wait=!Current()->cooldown || Current()->cooldown->completions()<2;
    if(stage==41) display_wait=CaptureFixtureBodies()<1;
    if(stage==43) display_wait=Current()->browser->GetMainFrame()->GetURL()!=options_.home || bool(Current()->cooldown);
    if(stage==44) display_wait=!smoke_display_checks_.count("capture_ordinary_fetch");
    if(stage==45) display_wait=Current()->browser->GetMainFrame()->GetURL()!=kCooldownNextUrl || !Current()->cooldown || !Current()->cooldown->ready();
    if(stage==46) display_wait=CaptureFixtureBodies()<=smoke_capture_bodies_;
    if(stage==47) display_wait=!cache_ || !cache_->stats().initialized;
    if(stage==48) display_wait=!smoke_cache_cleared_;
    if(stage==49) display_wait=!smoke_display_checks_.count("cache_cold_body") || cache_->stats().writes<smoke_cache_writes_+1;
    if(stage==55) display_wait=!smoke_display_checks_.count("cache_cookie_seed_body") || cache_->stats().writes<smoke_cache_writes_+2;
    if(stage==50) display_wait=!smoke_display_checks_.count("cache_hot_body") || cache_->hits()<smoke_cache_hits_+1;
    if(stage==51) display_wait=!smoke_display_checks_.count("cache_cookie_body") || !smoke_display_checks_.count("cache_private_body");
    if(stage==52) display_wait=!smoke_display_checks_.count("cache_disabled_body");
    if(stage==53) display_wait=!smoke_cache_cleared_;
    if(stage==54) display_wait=!smoke_display_checks_.count("cache_after_clear_body") || cache_->stats().writes<smoke_cache_writes_+3;
    if(stage==56) display_wait=!smoke_display_checks_.count("bookmark_fixture_ready") || !smoke_display_checks_.count("bookmark_script_blocked");
    if(stage==57) display_wait=next_id_<=smoke_bookmark_before_ || !tabs_.count(next_id_) || !tabs_.at(next_id_).browser ||
        !tabs_.at(next_id_).view || !tabs_.at(next_id_).completed_loads || !bookmark_popups_.empty();
    if(stage==58) display_wait=!smoke_display_checks_.count("bookmark_opener");
    if(stage==59) display_wait=tabs_.count(smoke_bookmark_tab_)!=0;
    if(stage==60) display_wait=!secondary || Current()->moba_pixels!=64 || secondary->moba_pixels!=64 || secondary_menu_width_!=80;
    if(stage==61) display_wait=!smoke_display_checks_.count("crop_viewport");
    if(stage==62) display_wait=!smoke_display_checks_.count("crop_menu_visible");

    if(stage==64) display_wait=!secondary || Current()->moba_pixels!=77 || secondary->moba_pixels!=77 || secondary_menu_width_!=96;
    if(stage==65) display_wait=!smoke_display_checks_.count("crop_zoom_viewport") || !smoke_display_checks_.count("crop_zoom_secondary_viewport");
    if(stage==66) display_wait=!secondary || Current()->moba_pixels!=64 || secondary->moba_pixels!=64 || secondary_menu_width_!=80;
    if(stage==67) display_wait=!smoke_download_complete_;
    if(stage==68) display_wait=!smoke_download_dialog_canceled_ || !smoke_download_terminal_cancel_;
    if(stage==69) display_wait=!smoke_download_canceled_;
    if(stage==70) display_wait=!Current()->downloads || Current()->browser->GetMainFrame()->GetURL()!=kDownloadsUrl || !Current()->completed_loads;
    if(stage==71) display_wait=!smoke_display_checks_.count("download_ui");
    if(stage==72) display_wait=!smoke_download_navigation_denied_;
    if(stage==73) display_wait=Current()->browser->GetMainFrame()->GetURL()!=options_.home;
    if(stage==74) display_wait=!smoke_display_checks_.count("download_fixture_ready");
    if(stage==75) {const auto url=Current()->browser->GetMainFrame()->GetURL().ToString();display_wait=!Current()->controller || url.substr(0,url.find('#'))!=proxy_url_;}
    if(stage==76) display_wait=!smoke_display_checks_.count("download_blob_fixture");
    if(stage==77) display_wait=!smoke_download_blob_complete_;
    if(stage==78) display_wait=Current()->downloads || Current()->browser->GetMainFrame()->GetURL()!=options_.home;
    if(stage==32) display_wait=display_wait || !NSApp.isActive;
    if(stage==42) display_wait=!Current()->cooldown || !Current()->cooldown->ready() || !secondary || !secondary->cooldown || !secondary->cooldown->ready();
#endif
    if(!ready || proxy_wait || dual_wait || display_wait || (stage==2 && tabs_.size()!=2) || (stage==1 && !Current()->zoom_ready)) {
      if(attempts>=100) {
#ifdef STARRYFISH_SHELL_SMOKE
        if(stage==6 || stage==7) std::cout<<"SHELL diagnostic_proxy_reload="<<tabs_.at(0).completed_loads<<","<<smoke_proxy_loads_
            <<","<<proxy_->ready()<<","<<proxy_->busy()<<","<<proxy_->verified()<<","<<proxy_->menu_loading()<<","<<proxy_reloads_<<std::endl;
        if(stage==64)std::cout<<"SHELL diagnostic_zoom_geometry="<<Current()->moba_pixels<<","<<(secondary?secondary->moba_pixels:-1)<<","<<secondary_menu_width_<<","<<Current()->browser->GetHost()->GetZoomLevel()<<","<<(secondary && secondary->browser?secondary->browser->GetHost()->GetZoomLevel():-99)<<std::endl;
        if(stage==57) std::cout<<"SHELL diagnostic_bookmark_input="<<(smoke_input_ && smoke_input_->complete())<<","<<(smoke_input_ && smoke_input_->success())<<","<<bookmark_popups_.size()<<","<<next_id_<<","<<smoke_bookmark_before_<<std::endl;
        if(stage>=47 && stage<=55 && cache_) std::cout<<"SHELL diagnostic_cache="<<cache_public_requests<<","<<cache_->hits()<<","<<cache_->stats().writes<<","<<cache_->stats().misses<<","<<cache_->stats().errors<<std::endl;
#endif
        exit_code=1; std::cout<<"SHELL ready=0\nSHELL diagnostic_stage="<<stage<<std::endl;
        CloseAll(true); return; }
      CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,int s,int a){self->Smoke(s,a);},CefRefPtr<Shell>(this),stage,attempts+1),100); return;
    }
    if(stage==0) {
      const bool control_visible=tabs_.at(0).view->IsVisible();HelperStatus(0);HelperStatus(1);
      const bool empty_scope=tabs_.at(0).view->IsVisible()==control_visible;
      std::cout<<"SHELL helper_empty_scope="<<empty_scope<<std::endl;if(!empty_scope)exit_code=1;
      const bool initial=tabs_.size()==2 && Current()->fixed && Current()->browser->GetMainFrame()->GetURL()==options_.home;
      CommandAction(CloseTab); const bool pinned=tabs_.size()==2 && !Current()->closing;
      const bool restored=options_.smoke_resume ? dark_&&alternate_&&width_==1200&&height_==800 : !dark_&&!alternate_;
      const bool display_restored=hide_loading_==options_.smoke_resume && (FeatureMenuItem(HideLoading).state==NSControlStateValueOn)==hide_loading_;
      std::cout<<"SHELL display_restored="<<display_restored<<std::endl;if(!display_restored) exit_code=1;
      const bool crop_restored=!hide_moba_ && hide_secondary_menu_!=options_.smoke_resume && secondary_menu_width_==(options_.smoke_resume?80:0) &&
          (FeatureMenuItem(HideSecondaryMenu).state==NSControlStateValueOn)==hide_secondary_menu_;
      std::cout<<"SHELL crop_restored="<<crop_restored<<std::endl;if(!crop_restored) exit_code=1;
      if(options_.smoke_resume) UpdateSecondaryMenu(true,0,true);
      const bool controls_ready=FeatureMenuItem(GameShortcuts) && FeatureMenuItem(PageScripts) &&
          controls_.count(GameShortcuts) && key_settings_ && !bindings_.master && options_.scripts.Bundle()=="Scripts";
      std::cout<<"SHELL game_controls="<<controls_ready<<std::endl;if(!controls_ready) exit_code=1;
      const bool cd_default=skill_settings_ && !skill_enabled_ && !skill_overlay_ && FeatureMenuItem(SkillCooldown).state==NSControlStateValueOff;
      std::cout<<"SHELL cd_default="<<cd_default<<std::endl;if(!cd_default) exit_code=1;
      std::cout<<"SHELL initial="<<initial<<"\nSHELL pinned="<<pinned<<"\nSHELL favicon="<<Current()->has_icon<<"\nSHELL settings_restored="<<restored<<std::endl;
      if(!initial||!pinned||!restored) exit_code=1;
      CefKeyEvent key; key.type=KEYEVENT_RAWKEYDOWN; key.modifiers=EVENTFLAG_COMMAND_DOWN; key.windows_key_code='T';
      if(!Key(key)) exit_code=1;
      stage=1;
    } else if(stage==1) {
      const bool created=tabs_.size()==3 && !Current()->fixed;
      CefKeyEvent key; key.type=KEYEVENT_RAWKEYDOWN; key.modifiers=EVENTFLAG_CONTROL_DOWN|EVENTFLAG_SHIFT_DOWN; key.windows_key_code=9;
      const bool previous_key=Key(key); const bool switched=Current()->fixed;
      key.modifiers=EVENTFLAG_CONTROL_DOWN; const bool next_key=Key(key);
      const int ordinary=selected_;
      key.modifiers=EVENTFLAG_COMMAND_DOWN; key.windows_key_code=0xBB; const bool zoom_key=Key(key);
      const bool zoom=Current()->browser->GetHost()->GetZoomLevel()>0;
      const bool independent=zoom && tabs_.at(1).browser->GetHost()->GetZoomLevel()==0;
      std::cout<<"SHELL zoom_independent="<<independent<<std::endl;if(!independent)exit_code=1;
      key.windows_key_code='0'; Key(key);
      const bool keyboard=previous_key&&next_key&&zoom_key&&zoom&&Current()->browser->GetHost()->GetZoomLevel()==0;
      std::cout<<"SHELL keyboard="<<keyboard<<std::endl; if(!keyboard) exit_code=1;
      if(alternate_) CommandAction(Layout);
      const auto compact_address=address_->GetBounds().width;
      bool compact=functions_->IsVisible() && header_->GetBounds().height==44;
#ifdef STARRYFISH_SHELL_SMOKE
      window_->ThemeChanged();
      compact=compact && toolbar_->GetBackgroundColor()==Colors().toolbar && functions_->GetBackgroundColor()==Colors().rail;
#endif
      if(!dark_) CommandAction(Theme);
      CommandAction(Layout);
      bool two_rows=!functions_->IsVisible() && header_->GetBounds().height==80 && address_->GetBounds().width>compact_address;
#ifdef STARRYFISH_SHELL_SMOKE
      const auto full=window_->GetSize();
      window_->SetSize(CefSize(640,full.height));window_->Layout();
      const auto last_tool=controls_.at(Layout)->GetBounds();
      two_rows=two_rows && toolbar_->GetBackgroundColor()==Colors().toolbar && controls_.at(Downloads)->IsDrawn() &&
          address_->GetBounds().width>=100 && last_tool.x+last_tool.width<=toolbar_->GetSize().width &&
          controls_.at(TarouHelper)->GetBounds().width>=64 && controls_.at(ArcarumHelper)->GetBounds().width>=64;
      window_->SetSize(full);window_->Layout();
#endif
      const auto original=tabs_bar_->GetBounds();
      tabs_bar_->SetSize(CefSize(91,36)); LayoutIconTabs();
      const auto left=tabs_.at(1).overlay->GetBoundsInScreen(),right=tabs_.at(ordinary).overlay->GetBoundsInScreen();
      const bool overlap=left.width==32 && right.width==32 && right.x==left.x+11 && HitTab(right.x,right.y+15)==ordinary;
      Select(1); tabs_bar_->SetSize(CefSize(91,36)); LayoutIconTabs();
      const bool order=HitTab(right.x,right.y+15)==ordinary;
      MiddlePointer(true,false,left.x,left.y+15); MiddlePointer(false,true,left.x,left.y+15);
      const bool pinned_middle=HitTab(left.x,left.y+15)==1 && !tabs_.at(1).closing;
      MiddlePointer(true,false,right.x,right.y+15); MiddlePointer(false,true,right.x+1000,right.y+15);
      const bool canceled_middle=!tabs_.at(ordinary).closing;
      tabs_bar_->SetBounds(original); window_->Layout(); LayoutIconTabs();
      std::cout<<"SHELL overlap="<<(overlap&&order)<<"\nSHELL middle_guard="<<(pinned_middle&&canceled_middle)<<std::endl;
      if(!overlap||!order||!pinned_middle||!canceled_middle) exit_code=1;
      std::cout<<"SHELL tabs="<<(created&&switched)<<"\nSHELL theme_layout="<<(dark_&&alternate_)<<"\nSHELL two_layouts="<<(compact&&two_rows)<<std::endl;
      if(!created||!switched||!dark_||!alternate_||!compact||!two_rows) exit_code=1;
      const auto close=tabs_.at(ordinary).overlay->GetBoundsInScreen();
      MiddlePointer(true,false,close.x+close.width-1,close.y+15); MiddlePointer(false,true,close.x+close.width-1,close.y+15);
      stage=2;
    } else if(stage==2) {
      const bool closed=tabs_.size()==2 && Current()->fixed;
      std::cout<<"SHELL close_tab="<<closed<<"\nSHELL geometry="<<(contents_->GetBounds().height>100 && address_->GetBounds().width>100)<<std::endl;
      if(!closed || !proxy_->ReadMenu()) exit_code=1;
      stage=3;
    } else if(stage==3) {
      const auto& menu=*proxy_->menu();
      const bool presets=std::find(menu.names.begin(),menu.names.end(),"acgpower")!=menu.names.end() &&
          std::find(menu.names.begin(),menu.names.end(),"岛风go")!=menu.names.end();
      const bool restore=proxy_reloads_==0 && (options_.smoke_uncertain ?
          !proxy_->verified() && proxy_->preference().uncertain && proxy_->preference().custom_name=="missing synthetic" && menu.current=="direct" : options_.smoke_resume ?
          proxy_->verified() && proxy_->preference().custom_name=="direct" && !proxy_->preference().uncertain : !proxy_->preference().choice);
      std::cout<<"SHELL proxy_presets="<<presets<<"\nSHELL proxy_restore="<<restore<<std::endl;
      if(!presets || !restore || !proxy_->Select("direct")) exit_code=1;
      stage=4;
    } else if(stage==4) {
      const bool selection=proxy_->preference().choice==gbrowser::ProxyAction::Custom && proxy_->preference().custom_name=="direct" &&
          !proxy_->preference().uncertain && proxy_reloads_==1;
      std::cout<<"SHELL proxy_selection="<<selection<<std::endl;
      if(!selection || !proxy_->ReadMenu()) exit_code=1;
      stage=5;
    } else if(stage==5) {
      const bool current=proxy_->menu()->current=="direct" && proxy_->verified() && proxy_reloads_==1;
      std::cout<<"SHELL proxy_current="<<current<<std::endl;
      if(!current || !proxy_->Select("direct")) exit_code=1;
      smoke_proxy_loads_=tabs_.at(0).completed_loads;
      tabs_.at(0).browser->Reload();stage=6;
    } else if(stage==6) {
      if(proxy_->verified() || proxy_reloads_!=1 || !proxy_->ReadMenu()) {
        std::cout<<"SHELL diagnostic_proxy_rebind="<<proxy_->verified()<<","<<proxy_reloads_<<","<<proxy_->menu_loading()<<std::endl;
        exit_code=1;CloseAll(true);return;
      }
      stage=7;
    } else if(stage==7) {
      const bool stale=!proxy_->verified() && proxy_->menu()->current=="direct" && proxy_reloads_==1;
      std::cout<<"SHELL proxy_navigation="<<stale<<std::endl;
      if(!stale || !proxy_->Select("direct")) exit_code=1;
      stage=8;
    } else if(stage==8) {
      const bool reconnect=proxy_->verified() && !proxy_->preference().uncertain && proxy_reloads_==2;
      std::cout<<"SHELL proxy_reconnect="<<reconnect<<std::endl;
      if(!reconnect) exit_code=1;
      smoke_window_=window_->GetBounds();if(alternate_) CommandAction(Layout);
      const auto work=window_->GetDisplay()->GetWorkArea();
      window_->SetBounds(CefRect(work.x+work.width-640,work.y+40,640,std::min(700,work.height-40)));
      Current()->browser->GetMainFrame()->LoadURL(options_.home+"#battle-a");
      stage=17;
    } else if(stage==17) {
      smoke_primary_=GameBounds(false);CommandAction(DualGame);stage=9;
    } else if(stage==9) {
      const auto main=GameBounds(false),left=GameBounds(true);
      const bool geometry=main.x==smoke_primary_.x && main.width==smoke_primary_.width && left.x+left.width+6==main.x &&
          secondary->window->IsVisible() && tabs_.at(1).window->IsVisible();
      Input(secondary_id_);const auto last=pointer_game_;Input(0);
      const auto toolbar=toolbar_->GetBoundsInScreen();PointerInput(toolbar.x+10,toolbar.y+10);
      const bool pointer=last==secondary_id_ && pointer_game_==last;
      Select(1);const bool selection=pointer_game_==1;
      std::cout<<"SHELL dual_geometry="<<geometry<<"\nSHELL dual_pointer="<<(pointer&&selection)<<std::endl;
      if(!geometry || !pointer || !selection) exit_code=1;
      smoke_old_secondary_=secondary_id_;CommandAction(DualGame);CommandAction(DualGame);stage=18;
    } else if(stage==18) {
      const bool rebuilt=dual_ && secondary_id_!=smoke_old_secondary_ && tabs_.size()==3 && !secondary_pending_ && !secondary->closing;
      std::cout<<"SHELL dual_lifecycle="<<rebuilt<<std::endl;if(!rebuilt) exit_code=1;
      smoke_old_secondary_=secondary_id_;secondary->browser->GetHost()->CloseBrowser(true);stage=19;
    } else if(stage==19) {
      const bool preserved=dual_ && !secondary_pending_ && !secondary_id_ && pointer_game_==selected_;
      std::cout<<"SHELL dual_unexpected_close="<<preserved<<std::endl;if(!preserved) exit_code=1;
      CommandAction(DualGame);CommandAction(DualGame);stage=20;
    } else if(stage==20) {
      smoke_secondary_loads_=secondary->completed_loads;CommandAction(CopyPrimary);stage=10;
    } else if(stage==10) {
      const bool reloaded=secondary->browser->GetMainFrame()->GetURL()==options_.home+"#battle-a" && secondary->completed_loads>smoke_secondary_loads_;
      std::cout<<"SHELL dual_same_url="<<reloaded<<std::endl;if(!reloaded) exit_code=1;
      Current()->browser->GetMainFrame()->LoadURL(options_.home+"#battle-b");stage=11;
    } else if(stage==11) {
      const bool independent=secondary->browser->GetMainFrame()->GetURL()==options_.home+"#battle-a";
      std::cout<<"SHELL dual_no_auto_copy="<<independent<<std::endl;if(!independent) exit_code=1;
      CommandAction(CopyPrimary);stage=12;
    } else if(stage==12) {
      const bool copied=secondary->browser->GetMainFrame()->GetURL()==Current()->browser->GetMainFrame()->GetURL();
      std::cout<<"SHELL dual_copy="<<copied<<std::endl;if(!copied) exit_code=1;
      AddTab(proxy_url_,false,true);stage=13;
    } else if(stage==13) {
      smoke_secondary_loads_=secondary->completed_loads;CommandAction(CopyPrimary);stage=14;
    } else if(stage==14) {
      const bool protected_source=Current()->controller && secondary->completed_loads==smoke_secondary_loads_ &&
          secondary->browser->GetMainFrame()->GetURL()==options_.home+"#battle-b";
      std::cout<<"SHELL dual_source_guard="<<protected_source<<std::endl;if(!protected_source) exit_code=1;
      CloseTabId(selected_);Select(1);if(!proxy_ || !proxy_->Select("direct")) {exit_code=1;CloseAll(true);return;} stage=15;
    } else if(stage==15) {
      const bool refreshed=proxy_reloads_==4 && secondary->completed_loads>smoke_secondary_loads_;
      std::cout<<"SHELL dual_proxy_refresh="<<refreshed<<std::endl;if(!refreshed) exit_code=1;
#ifdef STARRYFISH_SHELL_SMOKE
      Current()->browser->GetMainFrame()->LoadURL(kDisplayFixtureUrl);
      secondary->browser->GetMainFrame()->LoadURL(kDisplayFixtureUrl);stage=21;
    } else if(stage==21) {
      ProbeBuiltinScripts();
      if(hide_loading_) CommandAction(HideLoading);
      ProbeDisplay(selected_,"display_primary",DisplayAppearance(false,false));
      ProbeDisplay(secondary_id_,"display_secondary",DisplayAppearance(false,true));stage=22;
    } else if(stage==22) {
      ProbeDisplay(secondary_id_,"builtin_shared_storage","JSON.parse(localStorage.getItem('gbf-bookmark:data'))[0].name==='Synthetic retained bookmark' && JSON.parse(localStorage.getItem('gbf-bookmark:config')).hideDelay===7");
      CommandAction(HideLoading);
      const bool menu=hide_loading_ && FeatureMenuItem(HideLoading).state==NSControlStateValueOn;
      std::cout<<"SHELL display_menu="<<menu<<std::endl;if(!menu) exit_code=1;
      ProbeDisplay(selected_,"display_on_main",DisplayAppearance(true,false));
      ProbeDisplay(secondary_id_,"display_on_secondary",DisplayAppearance(true,true));stage=23;
    } else if(stage==23) {
      CommandAction(HideLoading);
      ProbeDisplay(selected_,"display_off_main",DisplayAppearance(false,false));
      ProbeDisplay(secondary_id_,"display_off_secondary",DisplayAppearance(false,true));stage=24;
    } else if(stage==24) {
      smoke_display_main_loads_=Current()->completed_loads;smoke_display_secondary_loads_=secondary->completed_loads;
      CommandAction(HideLoading);Current()->browser->Reload();secondary->browser->Reload();stage=25;
    } else if(stage==25) {
      ProbeDisplay(selected_,"builtin_reload","[...document.querySelectorAll('#gbf-bookmark-lacia a.bookmark-item-lacia')].some(a=>a.textContent.includes('Synthetic retained bookmark')) && JSON.parse(localStorage.getItem('gbf-bookmark:config')).hideDelay===7");
      ProbeDisplay(selected_,"display_reload_main",DisplayAppearance(true,false));
      ProbeDisplay(secondary_id_,"display_reload_secondary",DisplayAppearance(true,true));stage=26;
    } else if(stage==26) {
      smoke_bookmark_before_=next_id_;
      ProbeDisplay(selected_,"bookmark_script_blocked","window.open('https://game.granbluefantasy.jp/#synthetic-blocked','gbrowser-bookmark-middle-01234567-89ab-4def-8123-456789abcdef')===null");
      ProbeDisplay(selected_,"bookmark_fixture_ready",R"sf((()=>{
        window.__sfBookmarkOrigin='synthetic';const root=document.getElementById('gbf-bookmark-lacia');
        root.style.setProperty('opacity','1','important');const a=document.createElement('a');a.className='bookmark-item-lacia';
        a.href='https://game.granbluefantasy.jp/#synthetic-bookmark';a.id='synthetic-middle-link';a.textContent='synthetic';
        a.style.cssText='position:fixed!important;left:100px!important;top:100px!important;width:80px!important;height:40px!important;pointer-events:auto!important;z-index:2147483647';
        root.append(a);return document.elementFromPoint(140,120)?.closest('#synthetic-middle-link')===a;
      })())sf");stage=56;
    } else if(stage==56) {
      const bool no_script=next_id_==smoke_bookmark_before_ && bookmark_popups_.empty();
      std::cout<<"SHELL bookmark_no_script_tab="<<no_script<<std::endl;if(!no_script) exit_code=1;
      smoke_input_=new FixtureInput;smoke_input_->Send(Current()->browser);
      stage=57;
    } else if(stage==57) {
      const bool input=smoke_input_ && smoke_input_->complete() && smoke_input_->success();
      std::cout<<"SHELL bookmark_input="<<input<<std::endl;if(!input) exit_code=1;
      smoke_bookmark_tab_=next_id_;const auto& created=tabs_.at(smoke_bookmark_tab_);
      const bool attached=selected_==1 && created.browser->IsPopup() && !created.fixed && !created.controller &&
          created.url=="https://game.granbluefantasy.jp/#synthetic-bookmark" && Current()->url==kDisplayFixtureUrl && created.window && !created.window->IsVisible();
      std::cout<<"SHELL bookmark_background_tab="<<attached<<std::endl;if(!attached) exit_code=1;
      ProbeDisplay(smoke_bookmark_tab_,"bookmark_opener","!!window.opener && window.opener.__sfBookmarkOrigin==='synthetic' && window.opener.location.href==='https://game.granbluefantasy.jp/#starryfish-display-fixture' && window.name.startsWith('gbrowser-bookmark-middle-')");stage=58;
    } else if(stage==58) {
      CloseTabId(smoke_bookmark_tab_);stage=59;
    } else if(stage==59) {
      const bool preserved=selected_==1 && Current()->url==kDisplayFixtureUrl && bookmark_popups_.empty();
      std::cout<<"SHELL bookmark_close_preserves_source="<<preserved<<std::endl;if(!preserved) exit_code=1;
      smoke_crop_primary_=GameBounds(false);
      for(const int id:{selected_,secondary_id_}) tabs_.at(id).browser->GetMainFrame()->ExecuteJavaScript(R"sf((()=>{
        const m=document.getElementById('mobage-game-container');m.dataset.showMenubarWidth='64';m.style.cssText='position:fixed;left:64px;top:0';
        const menu=document.getElementById('submenu');menu.style.cssText='position:fixed;right:0;top:0;width:80px;height:80px';
        menu.innerHTML='<b class="btn-sub-setting"></b><b class="btn-sub-help"></b><b class="btn-sub-chat"></b>';
      })())sf",kDisplayFixtureUrl,0);stage=60;
    } else if(stage==60) {
      const auto primary=GameBounds(false),left=GameBounds(true),view=secondary->view->GetBounds();
      const bool menu=primary.x==smoke_crop_primary_.x && primary.width==smoke_crop_primary_.width &&
          left.width==primary.width-80 && left.x+left.width+6==primary.x && view.width==primary.width;
      std::cout<<"SHELL crop_menu_geometry="<<menu<<std::endl;if(!menu) exit_code=1;
      smoke_crop_viewport_=Current()->view->GetBounds().width;CommandAction(HideMoba);
      ProbeDisplay(selected_,"crop_viewport","window.innerWidth==="+std::to_string(smoke_crop_viewport_));stage=61;
    } else if(stage==61) {
      const auto view=Current()->view->GetBounds(),left=secondary->view->GetBounds();
      const bool crop=hide_moba_ && view.x==-64 && left.x==-64 && view.width==smoke_crop_viewport_ &&
          left.width==view.width && GameBounds(false).width==smoke_crop_primary_.width-64;
      std::cout<<"SHELL crop_moba_geometry="<<crop<<std::endl;if(!crop) exit_code=1;
      CommandAction(HideMoba);CommandAction(HideSecondaryMenu);
      ProbeDisplay(secondary_id_,"crop_menu_visible","getComputedStyle(document.getElementById('submenu')).visibility==='visible'");stage=62;
    } else if(stage==62) {
      const auto primary=GameBounds(false),left=GameBounds(true);
      const bool restored=!hide_moba_ && !hide_secondary_menu_ && primary.x==smoke_crop_primary_.x &&
          primary.width==smoke_crop_primary_.width && left.width==primary.width && Current()->view->GetBounds().x==0;
      std::cout<<"SHELL crop_restore="<<restored<<std::endl;if(!restored) exit_code=1;
      CommandAction(HideSecondaryMenu);
      Current()->browser->GetHost()->SetZoomLevel(1);secondary->browser->GetHost()->SetZoomLevel(1);stage=64;
    } else if(stage==64) {
      CommandAction(HideMoba);
      const bool zoom=hide_moba_ && Current()->view->GetBounds().x==-77 && secondary->view->GetBounds().x==-77 &&
          Current()->view->GetBounds().width==smoke_crop_viewport_ && secondary->view->GetBounds().width==smoke_crop_viewport_;
      std::cout<<"SHELL crop_zoom_geometry="<<zoom<<std::endl;if(!zoom) exit_code=1;
      for(int id:{selected_,secondary_id_})ProbeDisplay(id,id==selected_?"crop_zoom_viewport":"crop_zoom_secondary_viewport","Math.abs(window.innerWidth*1.2-"+std::to_string(smoke_crop_viewport_)+")<1.2 && Math.abs(document.getElementById('mobage-game-container').getBoundingClientRect().left-64)<0.01");stage=65;
    } else if(stage==65) {
      CommandAction(HideMoba);Current()->browser->GetHost()->SetZoomLevel(0);secondary->browser->GetHost()->SetZoomLevel(0);stage=66;
    } else if(stage==66) {
      for(const int id:{selected_,secondary_id_}) tabs_.at(id).browser->GetMainFrame()->ExecuteJavaScript(
          "document.getElementById('submenu').innerHTML='synthetic menu';document.getElementById('submenu').style.cssText='';",kDisplayFixtureUrl,0);
      CommandAction(HideSecondaryMenu);stage=63;
    } else if(stage==63) {
      AddTab(kDisplayFixtureUrl,false);stage=27;
    } else if(stage==27) {
      ProbeDisplay(selected_,"display_ordinary",DisplayAppearance(true,false));stage=28;
    } else if(stage==28) {
      ZoomView(Current()->browser,ZoomIn);Current()->browser->GetMainFrame()->LoadURL(options_.home);stage=29;
    } else if(stage==29) {
      const bool retained=Current()->browser->GetHost()->GetZoomLevel()==0.5 && tabs_.at(1).browser->GetHost()->GetZoomLevel()==0;
      std::cout<<"SHELL zoom_navigation="<<retained<<std::endl;if(!retained)exit_code=1;
      ProbeDisplay(selected_,"display_origin_guard","typeof window.__gbrowserGameUi==='undefined' && typeof window.__starryfishLoadingDisplay==='undefined' && !document.getElementById('gbrowser-secondary-bookmark-style') && typeof GM_xmlhttpRequest==='undefined' && window.BLHXFY!==true && !document.getElementById('gbf-bookmark-lacia') && localStorage.getItem('gbf-bookmark:data')===null");stage=30;
    } else if(stage==30) {
      CloseTabId(selected_);Select(1);Current()->browser->GetMainFrame()->LoadURL(kCooldownMainUrl);
      secondary->browser->GetMainFrame()->LoadURL(kCooldownSecondaryUrl);stage=31;
    } else if(stage==31) {
      std::cout<<"SHELL activation_requested=1"<<std::endl;
      window_->Activate();CommandAction(SkillCooldown);stage=32;
    } else if(stage==32) {
      const bool passive=cooldown_fixture_requests==0 && Current()->cooldown->requests()==0 && secondary->cooldown->requests()==0;
      std::cout<<"SHELL cd_passive="<<passive<<std::endl;if(!passive) exit_code=1;
      skill_overlay_->MoveTo(-100,10000);skill_overlay_->Resize(100,500,54,500,54);RefreshCooldown();
      const auto b=skill_overlay_->bounds();const auto a=contents_->GetBoundsInScreen();
      const bool geometry=skill_overlay_->visible() && skill_overlay_->percent()==200 && b.x>=a.x && b.y>=a.y && b.x+b.width<=a.x+a.width && b.y+b.height<=a.y+a.height;
      std::cout<<"SHELL cd_geometry="<<geometry<<std::endl;if(!geometry){std::cout<<"SHELL diagnostic_cd_geometry="<<skill_overlay_->visible()<<","<<skill_overlay_->percent()<<","<<b.x<<","<<b.y<<","<<b.width<<","<<b.height<<","<<a.x<<","<<a.y<<","<<a.width<<","<<a.height<<std::endl;exit_code=1;}
      skill_overlay_->SetPercent(150);
      Current()->browser->GetMainFrame()->ExecuteJavaScript("fetch('/rest/raid/start.json').then(r=>r.json())",kCooldownMainUrl,0);
      secondary->browser->GetMainFrame()->ExecuteJavaScript("fetch('/rest/raid/ability_result.json').then(r=>r.json())",kCooldownSecondaryUrl,0);stage=33;
    } else if(stage==33) {
      Select(1);RefreshCooldown();const auto main=skill_overlay_->snapshot();
      const bool primary=!skill_overlay_->secondary() && main.cells[0][0]==3 && main.cells[0][1]==0 && main.cells[0][2]==gbrowser::cooldown::kMissing && main.cells[2][0]==gbrowser::cooldown::kUnknown;
      if(!options_.smoke_resume) {
        options_.root->CreateFile("cd-strip-dark.png",skill_overlay_->RenderFixture());
        CommandAction(Theme);RefreshCooldown();options_.root->CreateFile("cd-strip-light.png",skill_overlay_->RenderFixture());
        CommandAction(Theme);RefreshCooldown();
      }
      Input(secondary_id_);const bool left=skill_overlay_->secondary() && skill_overlay_->snapshot().cells[0][0]==9;
      Input(0);const bool guard=skill_overlay_->secondary() && pointer_game_==secondary_id_;
      std::cout<<"SHELL cd_main="<<primary<<"\nSHELL cd_secondary="<<left<<"\nSHELL cd_source_guard="<<guard<<std::endl;
      if(!primary || !left || !guard) exit_code=1;
      Select(1);Current()->browser->GetMainFrame()->LoadURL(kCooldownNextUrl);stage=34;
    } else if(stage==34) {
      const bool reset=skill_overlay_->snapshot().cells[0][0]==gbrowser::cooldown::kUnknown;
      std::cout<<"SHELL cd_route_reset="<<reset<<std::endl;if(!reset) exit_code=1;
      CommandAction(SkillCooldown);const bool disabled=!skill_enabled_ && !Current()->cooldown && !secondary->cooldown && !skill_overlay_->visible();
      std::cout<<"SHELL cd_disable="<<disabled<<std::endl;if(!disabled) exit_code=1;
      CommandAction(SkillCooldown);stage=35;
    } else if(stage==35) {
      const bool reopened=skill_overlay_->percent()==150 && skill_overlay_->snapshot().cells[0][0]==gbrowser::cooldown::kUnknown && cooldown_fixture_requests==2 && Current()->cooldown->completions()==0 && secondary->cooldown->completions()==0;
      std::cout<<"SHELL cd_reopen="<<reopened<<std::endl;if(!reopened) exit_code=1;
      CaptureFixtureCall("gbf_capture_start",true);stage=37;
    } else if(stage==37) {
      const auto page=CaptureFixtureCall("gbf_capture_read");const auto records=page->GetList("records");std::set<int> ready_views;
      for(size_t i=0;records && i<records->GetSize();++i) {
        const auto record=records->GetDictionary(i);
        if(record->GetString("kind")=="observer_ready") ready_views.insert(record->GetInt("view_id"));
      }
      const bool ready=capture_server_ && ready_views==std::set<int>{selected_,secondary_id_};
      const bool rolling=page->GetString("mode")=="rolling" && page->GetInt("retention_seconds")==600 &&
          page->GetDouble("deadline_ms")==0 && window_->GetTitle().ToString().find("持续采集")!=std::string::npos;
      std::cout<<"SHELL capture_rolling="<<rolling<<std::endl;if(!rolling) exit_code=1;
      std::cout<<"SHELL capture_ready="<<ready<<std::endl;if(!ready) exit_code=1;
      CaptureFixtureFetch(selected_);CaptureFixtureFetch(secondary_id_);stage=38;
    } else if(stage==38) {
      const auto page=CaptureFixtureCall("gbf_capture_read");const auto records=page->GetList("records");std::set<int> bodies;
      bool identity=true,request_body=false,response_body=false,headers=false;
      for(size_t i=0;records && i<records->GetSize();++i) {
        const auto record=records->GetDictionary(i);const auto kind=record->GetString("kind");
        identity=identity && record->GetString("capture_id")==smoke_capture_id_ && (record->GetInt("view_id")==selected_ || record->GetInt("view_id")==secondary_id_);
        if(kind=="response_body") {bodies.insert(record->GetInt("view_id"));auto json=record->GetDictionary("json");response_body=response_body || (json && json->GetString("token")=="[REDACTED]");}
        if(kind=="request") {
          const auto body=record->GetDictionary("body");const auto json=body?body->GetDictionary("json"):nullptr;
          request_body=request_body || (json && json->GetString("token")=="[REDACTED]" && json->GetInt("damage")==42);
          const auto values=record->GetDictionary("headers");if(values) {CefDictionaryValue::KeyList keys;values->GetKeys(keys);
            for(const auto& key:keys) if(gbrowser::capture::Lower(key)=="authorization") headers=headers || values->GetString(key)=="[REDACTED]";}
        }
      }
      auto encoded=CefValue::Create();encoded->SetDictionary(page);const auto text=CefWriteJSON(encoded,JSON_WRITER_DEFAULT).ToString();
      const bool clean=identity && bodies==std::set<int>{selected_,secondary_id_} && request_body && response_body && headers && text.find("synthetic-secret")==text.npos;
      std::cout<<"SHELL capture_http="<<clean<<std::endl;if(!clean) exit_code=1;
      CaptureFixtureCall("gbf_capture_stop");smoke_capture_count_=capture_.Current().record_count;
      const bool independent=Current()->cooldown && Current()->cooldown->ready() && Current()->cooldown->snapshot().cells[0][0]==3 && secondary->cooldown;
      std::cout<<"SHELL capture_stop_cd="<<independent<<std::endl;if(!independent) exit_code=1;
      CaptureFixtureFetch(selected_);stage=39;
    } else if(stage==39) {
      const bool stopped=capture_.Current().record_count==smoke_capture_count_ && Current()->cooldown->snapshot().cells[0][0]==3;
      CaptureFixtureCall("gbf_capture_clear");
      const bool clear=stopped && capture_.Current().record_count==0 && Current()->cooldown && Current()->cooldown->snapshot().cells[0][0]==3;
      std::cout<<"SHELL capture_clear_cd="<<clear<<std::endl;if(!clear) exit_code=1;
      CaptureFixtureCall("gbf_capture_start");CommandAction(SkillCooldown);stage=40;
    } else if(stage==40) {
      const bool live=!skill_enabled_ && Current()->cooldown && Current()->cooldown->ready() && secondary->cooldown && !capture_.Active().empty();
      std::cout<<"SHELL cd_stop_capture="<<live<<std::endl;if(!live) exit_code=1;
      CaptureFixtureFetch(selected_);stage=41;
    } else if(stage==41) {
      const bool independent=Current()->cooldown->snapshot().cells[0][0]==gbrowser::cooldown::kUnknown && CaptureFixtureBodies()>=1;
      if(!independent) exit_code=1;
      Current()->browser->GetMainFrame()->LoadURL(options_.home);stage=43;
    } else if(stage==43) {
      smoke_capture_count_=capture_.Current().record_count;smoke_display_sources_["capture_ordinary_fetch"]=selected_;
      Current()->browser->GetMainFrame()->ExecuteJavaScript("fetch('/home').then(r=>console.info('SF_DISPLAY capture_ordinary_fetch='+(r.ok?1:0))).catch(()=>console.info('SF_DISPLAY capture_ordinary_fetch=0'))",options_.home,0);stage=44;
    } else if(stage==44) {
      const bool excluded=!Current()->cooldown && capture_.Current().record_count==smoke_capture_count_ && secondary->cooldown && !capture_.Active().empty();
      std::cout<<"SHELL capture_leave_game="<<excluded<<std::endl;if(!excluded) exit_code=1;
      Current()->browser->GetMainFrame()->LoadURL(kCooldownNextUrl);stage=45;
    } else if(stage==45) {
      smoke_capture_cursor_=capture_.Current().next_cursor;smoke_capture_bodies_=CaptureFixtureBodies();CaptureFixtureFetch(selected_);stage=46;
    } else if(stage==46) {
      const auto page=CaptureFixtureCall("gbf_capture_read");const auto records=page->GetList("records");bool returned=false;
      for(size_t i=0;records && i<records->GetSize();++i) {
        const auto item=records->GetDictionary(i);const auto json=item->GetDictionary("json");
        returned|=item->GetString("kind")=="response_body" && item->GetInt("record_id")>static_cast<int>(smoke_capture_cursor_) &&
            item->GetInt("view_id")==selected_ && item->GetString("capture_id")==smoke_capture_id_ && json && json->GetString("token")=="[REDACTED]";
      }
      returned=returned && Current()->cooldown && Current()->cooldown->snapshot().cells[0][0]==gbrowser::cooldown::kUnknown;
      std::cout<<"SHELL capture_return_game="<<returned<<std::endl;if(!returned) exit_code=1;
      CaptureFixtureCall("gbf_capture_stop");CaptureFixtureCall("gbf_capture_clear");
      const bool detached=!Current()->cooldown && !secondary->cooldown;
      std::cout<<"SHELL capture_consumers_detach="<<detached<<std::endl;if(!detached) exit_code=1;
      stage=47;
    } else if(stage==47) {
      const bool restored=cache_ && cache_->stats().available && cache_enabled_==!options_.smoke_resume && cache_->stats().files==(options_.smoke_resume?1:0) &&
          (FeatureMenuItem(CacheToggle).state==NSControlStateValueOn)==cache_enabled_;
      std::cout<<"SHELL cache_restored="<<restored<<std::endl;if(!restored) exit_code=1;
      if(!cache_enabled_) CommandAction(CacheToggle);
      smoke_cache_cleared_=false;cache_->Clear([self=CefRefPtr<Shell>(this)](bool ok){self->smoke_cache_cleared_=ok;});stage=48;
    } else if(stage==48) {
      smoke_cache_writes_=cache_->stats().writes;smoke_cache_hits_=cache_->hits();
      CacheFixtureLoad("cache_cold_body",kCachePublicUrl);stage=49;
    } else if(stage==49) {
      const bool cold=cache_public_requests==1 && cache_->stats().files==1 && cache_->hits()==smoke_cache_hits_;
      std::cout<<"SHELL cache_cold="<<cold<<std::endl;if(!cold) exit_code=1;
      CacheFixtureLoad("cache_cookie_seed_body",kCacheCookieUrl);stage=55;
    } else if(stage==55) {
      const bool seed=cache_cookie_requests==1 && cache_cookie_seen==0 && cache_->stats().files==2;
      std::cout<<"SHELL cache_cookie_seed="<<seed<<std::endl;if(!seed) exit_code=1;
      CacheFixtureLoad("cache_hot_body",kCachePublicUrl);stage=50;
    } else if(stage==50) {
      const bool hot=cache_public_requests==1 && cache_->stats().writes==smoke_cache_writes_+2;
      std::cout<<"SHELL cache_hot="<<hot<<std::endl;if(!hot) exit_code=1;
      CacheFixtureLoad("cache_cookie_body",kCacheCookieUrl,true);CacheFixtureLoad("cache_private_body",kCachePrivateUrl);stage=51;
    } else if(stage==51) {
      const bool guard=cache_cookie_requests==2 && cache_cookie_seen==1 && cache_private_requests==1 && cache_->stats().files==2 && cache_->stats().writes==smoke_cache_writes_+2;
      std::cout<<"SHELL cache_credentials_private="<<guard<<std::endl;if(!guard) exit_code=1;
      CommandAction(CacheToggle);CacheFixtureLoad("cache_disabled_body",kCachePublicUrl);stage=52;
    } else if(stage==52) {
      const bool disabled=!cache_enabled_ && !cache_->enabled() && cache_public_requests==2 && cache_->hits()==smoke_cache_hits_+1 && cache_->stats().writes==smoke_cache_writes_+2;
      std::cout<<"SHELL cache_disabled="<<disabled<<std::endl;if(!disabled) exit_code=1;
      CommandAction(CacheToggle);smoke_cache_cleared_=false;
      cache_->Clear([self=CefRefPtr<Shell>(this)](bool ok){self->smoke_cache_cleared_=ok;});stage=53;
    } else if(stage==53) {
      const bool empty=cache_->stats().files==0;
      std::cout<<"SHELL cache_clear="<<empty<<std::endl;if(!empty) exit_code=1;
      CacheFixtureLoad("cache_after_clear_body",kCachePublicUrl);stage=54;
    } else if(stage==54) {
      const bool fresh=cache_public_requests==3 && cache_->hits()==smoke_cache_hits_+1 && cache_->stats().files==1;
      std::cout<<"SHELL cache_after_clear="<<fresh<<std::endl;if(!fresh) exit_code=1;
      CommandAction(CacheToggle);CloseTabId(smoke_cache_tab_);smoke_cache_tab_=0;Select(1);
      Current()->browser->GetMainFrame()->LoadURL(options_.home);stage=73;
    } else if(stage==73) {
      smoke_download_root_=PrivateDirectory::CreateUnder(options_.root->path(),options_.smoke_uncertain?"Downloads-uncertain":options_.smoke_resume?"Downloads-resume":"Downloads-fresh");
      smoke_download_root_->CreateFile("protected.txt","synthetic existing file\n");
      ProbeDisplay(selected_,"download_fixture_ready","(()=>{const a=document.createElement('a');a.href='/download-complete';a.textContent='Synthetic download fixture';a.style.cssText='position:fixed;left:100px;top:100px;width:80px;height:40px;z-index:2147483647';document.body.append(a);return document.elementFromPoint(140,120)===a;})()");stage=74;
    } else if(stage==74) {
      smoke_download_kind_="complete";smoke_input_=new FixtureInput;smoke_input_->Send(Current()->browser,"left");stage=67;
    } else if(stage==67) {
      const bool input=smoke_input_ && smoke_input_->complete() && smoke_input_->success();
      std::cout<<"SHELL download_input="<<input<<std::endl;if(!input) exit_code=1;
      smoke_download_kind_="dialog-cancel";Current()->browser->GetHost()->StartDownload(options_.fixture_origin+"/download-dialog-cancel");stage=68;
    } else if(stage==68) {
      const bool canceled=smoke_download_root_->Read("protected.txt")=="synthetic existing file\n" && smoke_download_dialogs_==2;
      std::cout<<"SHELL download_dialog_cancel="<<canceled<<std::endl;if(!canceled) exit_code=1;
      smoke_download_kind_="cancel";Current()->browser->GetHost()->StartDownload(options_.fixture_origin+"/download-cancel");stage=69;
    } else if(stage==69) {
      const bool canceled=smoke_download_cancel_requested_ && !std::filesystem::exists(smoke_download_root_->path()/"cancel.bin") && smoke_download_dialogs_==3;
      std::cout<<"SHELL download_progress_cancel="<<canceled<<std::endl;if(!canceled) exit_code=1;
      CommandAction(ProxySettings);stage=75;
    } else if(stage==75) {
      const auto frame=Current()->browser->GetMainFrame();
      frame->ExecuteJavaScript(R"sf((()=>{
        const a=document.createElement('a');a.id='__sfSyntheticExport';a.href=URL.createObjectURL(new Blob(['{"synthetic_export":true}'],{type:'application/json'}));
        a.download='synthetic-export.json';a.textContent='Synthetic extension export';
        a.style.cssText='position:fixed;left:100px;top:100px;width:80px;height:40px;z-index:2147483647';
        document.body.append(a);
      })())sf",frame->GetURL(),0);
      ProbeExportLink(selected_,0);stage=76;
    } else if(stage==76) {
      smoke_download_kind_="blob";smoke_input_=new FixtureInput;smoke_input_->Send(Current()->browser,"left");stage=77;
    } else if(stage==77) {
      const bool input=smoke_input_ && smoke_input_->complete() && smoke_input_->success() && smoke_download_dialogs_==4;
      std::cout<<"SHELL download_blob_input="<<input<<std::endl;if(!input) exit_code=1;
      CloseTabId(selected_);Select(1);
      CefKeyEvent key;key.type=KEYEVENT_RAWKEYDOWN;key.modifiers=EVENTFLAG_COMMAND_DOWN|EVENTFLAG_SHIFT_DOWN;key.windows_key_code='J';
      const bool dispatched=Key(key) && Current()->downloads;
      std::cout<<"SHELL download_shortcut="<<dispatched<<std::endl;if(!dispatched) exit_code=1;stage=70;
    } else if(stage==70) {
      smoke_download_tab_=selected_;
      const int before=next_id_;CommandAction(Downloads);
      const bool reused=next_id_==before && Current()->downloads && !Current()->fixed;
      std::cout<<"SHELL download_tab_reuse="<<reused<<std::endl;if(!reused) exit_code=1;
      ProbeDisplay(selected_,"download_ui","location.href==='chrome://downloads/' && !!document.querySelector('downloads-manager')?.shadowRoot");stage=71;
    } else if(stage==71) {
      Current()->browser->GetMainFrame()->LoadURL("chrome://settings/");stage=72;
    } else if(stage==72) {
      const bool guarded=Current()->browser->GetMainFrame()->GetURL()==kDownloadsUrl && !Allowed(kDownloadsUrl,false,false);
      std::cout<<"SHELL download_ui_guard="<<guarded<<std::endl;if(!guarded) exit_code=1;
      address_->SetText(options_.home);CefKeyEvent key;key.type=KEYEVENT_RAWKEYDOWN;key.windows_key_code=13;
      OnKeyEvent(address_,key);stage=78;
    } else if(stage==78) {
      const bool separate=selected_!=smoke_download_tab_ && !Current()->downloads && IsDownloads(smoke_download_tab_) &&
          tabs_.at(smoke_download_tab_).browser->GetMainFrame()->GetURL()==kDownloadsUrl;
      std::cout<<"SHELL download_address="<<separate<<std::endl;if(!separate) exit_code=1;
      CloseTabId(selected_);CloseTabId(smoke_download_tab_);Select(1);Current()->browser->GetMainFrame()->LoadURL(kCooldownNextUrl);CommandAction(SkillCooldown);stage=42;
    } else if(stage==42) {
      Input(secondary_id_);CommandAction(DualGame);stage=36;
    } else if(stage==36) {
      RefreshCooldown();const bool source=!skill_overlay_->secondary() && pointer_game_==selected_;
      std::cout<<"SHELL cd_close_source="<<source<<std::endl;if(!source) exit_code=1;
      CommandAction(SkillCooldown);Current()->browser->GetMainFrame()->LoadURL(options_.home);
      if(!alternate_) CommandAction(Layout);window_->SetBounds(smoke_window_);stage=16;
#endif
    } else {
      const bool closed=!dual_ && !secondary_id_ && pointer_game_==selected_ && window_->GetBounds().width==smoke_window_.width;
      std::cout<<"SHELL dual_close="<<closed<<std::endl;if(!closed) exit_code=1;
      CloseAll(true);return;
    }
    CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Shell> self,int next){self->Smoke(next,0);},CefRefPtr<Shell>(this),stage),100);
  }
  ShellOptions options_;
  std::unique_ptr<AtomicState> key_settings_, skill_settings_;
  gbrowser::characters::Bindings bindings_ = gbrowser::characters::Defaults();
  cef::GameKeyRouter game_keys_;
  std::optional<gbrowser::PageFeatures> pending_scripts_;
  AtomicState settings_,pane_settings_,display_settings_,cache_settings_,crop_settings_,helper_settings_;
  std::array<HelperPane,2> helpers_;
  gbrowser::TarouPaneBinding tarou_binding_;
  CefRefPtr<HelperDocument> target_document_,zoom_document_;
  uint64_t target_serial_=0;int primary_target_=0;bool target_query_=false,target_valid_=false,target_attempted_=false;
  std::shared_ptr<cache::Service> cache_;
  bool cache_enabled_=true;
  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefPanel> toolbar_,tabs_bar_,contents_,header_,body_,functions_,rail_space_;
  CefRefPtr<CefImage> pinned_symbol_,page_symbol_;
  CefRefPtr<CefTextfield> address_;
  CefRefPtr<CefLabelButton> add_;
  CefRefPtr<CefOverlayController> add_overlay_;
  std::map<int,CefRefPtr<CefLabelButton>> controls_;
  std::map<int,Tab> tabs_;
  std::map<int,CefRefPtr<CefBrowser>> popups_;
  CefRefPtr<LoginClient> login_client_;
  CefRefPtr<LoginChannelProbe> login_probe_;
  LoginIntent login_intent_;
  uint64_t login_attempt_=0;int login_popup_id_=-1;
  std::map<int,AuxiliaryWindow> auxiliary_windows_;
  std::array<std::shared_ptr<const std::set<std::string>>,2> helper_assets_;
  std::map<int,BookmarkPopup> bookmark_popups_;
  CefRefPtr<ProxyController> proxy_;
  std::vector<std::string> proxy_names_;
  size_t proxy_reloads_=0;
  int secondary_id_=0,pointer_game_=0,command_view_=0,game_width_=0;
  bool dual_=false,secondary_pending_=false;
  bool primary_document_ready_=false,primary_document_failed_=false;
  bool hide_loading_=false;
  CaptureSession capture_;
  std::unique_ptr<CaptureServer> capture_server_;
  std::string capture_label_;
  bool skill_enabled_=false;
  uint64_t skill_tick_=0;
  std::unique_ptr<CooldownOverlay> skill_overlay_;
#ifdef STARRYFISH_SHELL_SMOKE
  CefRefPtr<FixtureInput> smoke_input_;
  int dual_created_=0;
  bool dual_created_early_=false;
  int smoke_login_created_=0,smoke_login_closed_=0,smoke_login_probe_results_=0,smoke_login_reloads_=0;
  bool smoke_login_native_proof_=true,smoke_login_grace_=true;
  std::chrono::steady_clock::time_point smoke_login_last_close_{};
  uint64_t smoke_login_loads_=0;
  int smoke_login_bridge_before_=0;
  int smoke_bookmark_before_=0,smoke_bookmark_tab_=0;
  int smoke_cache_tab_=0;
  bool smoke_cache_cleared_=false;
  uint64_t smoke_cache_writes_=0,smoke_cache_hits_=0;
  std::string smoke_capture_id_;
  size_t smoke_capture_count_=0,smoke_capture_bodies_=0;
  uint64_t smoke_capture_cursor_=0;
  std::map<std::string,int> smoke_display_sources_;
  std::map<std::string,bool> smoke_display_checks_;
  uint64_t smoke_display_main_loads_=0,smoke_display_secondary_loads_=0;
#endif
  std::string secondary_source_;
  CefRect smoke_window_,smoke_primary_;
  CefRect smoke_crop_primary_;int smoke_crop_viewport_=0;
#ifdef STARRYFISH_SHELL_SMOKE
 public:
  bool smoke_download_navigation_denied_=false;
 private:
  int helper_target_=0,helper_tarou_=0,helper_arcarum_=0,helper_retired_=0;std::string helper_frame_;
  int helper_aux_browser_=0;
  int helper_aux_created_=0,helper_aux_closed_=0,helper_aux_created_before_=0,helper_aux_closed_before_=0;
  int helper_window_pointer_=0,helper_window_command_=0,helper_window_selected_=0;
  bool helper_window_export_started_=false;
  int helper_worker_created_=0;
  uint64_t helper_worker_loads_=0;
  bool helper_late_reply_=false;
  bool helper_crash_pending_=false;
  std::map<int,int> helper_render_terminations_;
  std::set<int> helper_aux_terminations_;
  std::shared_ptr<AuxiliaryAccess> helper_crash_access_;
  int helper_crash_aux_id_=0,helper_crash_retired_=0;
  int helper_crash_secondary_=0;
  size_t helper_crash_proxy_reloads_=0;
  uint64_t helper_crash_main_epoch_=0,helper_crash_side_epoch_=0,helper_crash_main_loads_=0,helper_crash_side_loads_=0;
  std::optional<std::string> helper_crash_preference_;
  bool helper_proxy_selected_=false;
  size_t helper_capture_before_=0,helper_cd_before_=0;
  CefRefPtr<FixtureEvaluation> helper_evaluation_;std::string helper_evaluation_key_;
  std::shared_ptr<PrivateDirectory> smoke_download_root_;
  std::string smoke_download_kind_;
  int smoke_download_dialogs_=0,smoke_download_tab_=0;
  bool smoke_download_blob_complete_=false;
  bool smoke_download_pause_requested_=false,smoke_download_pause_observed_=false;
  int64_t smoke_download_pause_bytes_=0;
  bool smoke_download_complete_=false,smoke_download_dialog_canceled_=false,smoke_download_terminal_cancel_=false,
      smoke_download_cancel_requested_=false,smoke_download_canceled_=false;
#endif
  uint64_t smoke_secondary_loads_=0,smoke_proxy_loads_=0;
  int smoke_old_secondary_=0;
  int controller_load_attempts_=0;
  bool controller_crashed_=false;
  CefRefPtr<cef::ModelView> model_;
  uint64_t model_generation_ = 0;
  int selected_=0,next_id_=0,width_=1200,height_=800,middle_pressed_=0;
  bool hide_moba_=false,hide_secondary_menu_=true;int secondary_menu_width_=0;
  bool dark_=false,alternate_=false,closing_=false,main_started_=false,positioning_icons_=false;
  std::string proxy_url_,switch_profile_;
  starryfish::browser::PageSearch search_;
  std::array<std::string,2> helper_origins_;
  std::filesystem::path cleanup_remnant_;
  bool cleanup_on_close_=false,cleanup_cancellation_=false;
#ifdef STARRYFISH_SHELL_SMOKE
  bool cleanup_stayed_=false,cleanup_proxy_seeded_=false;
  int cleanup_proxy_id_=0,cleanup_primary_id_=0,cleanup_unload_id_=1;uint64_t cleanup_proxy_reloads_=0;std::optional<std::string> cleanup_proxy_record_;
#endif
  std::unique_ptr<AtomicState> update_setting_;
  std::shared_ptr<PreparedUpdate> pending_update_;
  std::shared_ptr<ExportRequest> pending_export_;
  bool checking_preview_ = false, auto_preview_ = false;
  bool helper_installing_=false,helper_close_requested_=false,helper_force_close_=false,helper_restart_=false;
  bool helper_storage_failed_=false;
  IMPLEMENT_REFCOUNTING(Shell);
};
bool BrowserDelegate::OnPopupBrowserViewCreated(CefRefPtr<CefBrowserView>,CefRefPtr<CefBrowserView> popup,bool devtools) {
#ifdef STARRYFISH_SHELL_SMOKE
  std::cout<<"SHELL diagnostic_bookmark_view="<<devtools<<","<<(popup->GetBrowser()?popup->GetBrowser()->GetIdentifier():0)<<std::endl;
#endif
  return !devtools && owner_->AttachBookmark(popup);
}
void PageClient::OnBeforePopupAborted(CefRefPtr<CefBrowser> browser,int popup_id) {owner_->AbortBookmark(browser->GetIdentifier(),popup_id);owner_->AbortLogin(browser->GetIdentifier(),popup_id);}
PageClient::PageClient(Shell* owner,int tab,bool popup):owner_(owner),tab_(tab),popup_(popup),downloads_(owner->IsDownloads(tab)),resource_allowed_(owner->ResourcePolicy()),cache_(owner->Cache()),cache_view_(owner->CacheView(tab,popup)){
#ifdef STARRYFISH_SHELL_SMOKE
  login_fixture_=owner->IsLoginFixture();
#endif
}
void PageClient::OnAfterCreated(CefRefPtr<CefBrowser> browser) { owner_->Created(tab_,popup_,browser); }
void TabWindow::OnWindowCreated(CefRefPtr<CefWindow> window) {
  owner_->TabWindowCreated(id_,window); owner_->HelperWindowContents(id_,window,view_); owner_->PositionTabs();
}
bool TabWindow::CanResize(CefRefPtr<CefWindow>){return owner_->IsHelper(id_);}
void TabWindow::OnWindowBoundsChanged(CefRefPtr<CefWindow> window,const CefRect&){if(owner_->IsHelper(id_))window->Layout();}
void TabWindow::OnWindowActivationChanged(CefRefPtr<CefWindow>, bool active) {
  if (!active) owner_->CancelGameKeys(id_);
}
void TabWindow::OnWindowDestroyed(CefRefPtr<CefWindow>) { view_=nullptr; owner_->TabWindowDestroyed(id_); }
CefRefPtr<CefWindow> TabWindow::GetParentWindow(CefRefPtr<CefWindow>,bool* menu,bool*) { *menu=false; return owner_->IsHelper(id_)?nullptr:owner_->ParentWindow(); }
void PageClient::OnBeforeClose(CefRefPtr<CefBrowser> browser) { owner_->Closed(tab_,popup_,browser->GetIdentifier()); }
void PageClient::OnAddressChange(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame> frame,const CefString& url) { if(frame->IsMain() && !popup_) owner_->AddressChanged(tab_,url); }
void PageClient::OnTitleChange(CefRefPtr<CefBrowser>,const CefString& title) { if(!popup_) owner_->TitleChanged(tab_,title); }
void PageClient::OnFaviconURLChange(CefRefPtr<CefBrowser>,const std::vector<CefString>& urls) { if(!popup_) owner_->Favicon(tab_,urls); }
void PageClient::OnLoadingStateChange(CefRefPtr<CefBrowser>,bool loading,bool,bool) { if(!popup_) owner_->Loading(tab_,loading); }
#ifdef STARRYFISH_SHELL_SMOKE
bool PageClient::OnConsoleMessage(CefRefPtr<CefBrowser>,cef_log_severity_t,const CefString& message,const CefString&,int) {
  owner_->DisplayResult(tab_,message);return true;
}
#endif
void PageClient::OnLoadError(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame> frame,ErrorCode code,const CefString&,const CefString&) {
#ifdef STARRYFISH_SHELL_SMOKE
  std::cout<<"SHELL diagnostic_load_error="<<tab_<<","<<static_cast<int>(code)<<std::endl;
#endif
  if(frame->IsMain() && !popup_) owner_->DocumentFailed(tab_,code);
}
void PageClient::OnRenderProcessTerminated(CefRefPtr<CefBrowser>,TerminationStatus,int,const CefString&){if(!popup_)owner_->RendererTerminated(tab_);}
void PageClient::OnLoadStart(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame> frame,TransitionType) { if(frame->IsMain() && !popup_) owner_->DocumentStarted(tab_); }
void PageClient::OnLoadEnd(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame> frame,int status) { if(frame->IsMain() && !popup_) owner_->DocumentLoaded(tab_,status); }
bool PageClient::OnBeforeBrowse(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame> frame,CefRefPtr<CefRequest> request,bool,bool) {
  if(!frame->IsMain()) return false;
  if(!owner_->AllowedForTab(tab_,request->GetURL(),popup_,downloads_)) {
#ifdef STARRYFISH_SHELL_SMOKE
    if(downloads_ && request->GetURL()=="chrome://settings/") owner_->smoke_download_navigation_denied_=true;
    std::cout<<"SHELL diagnostic_navigation_denied="<<tab_<<","<<owner_->IsController(tab_)<<std::endl;
#endif
    return true;
  }
  if(!popup_) owner_->Navigation(tab_);
  return false;
}
CefRefPtr<CefResourceRequestHandler> PageClient::GetResourceRequestHandler(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,CefRefPtr<CefRequest> request,bool navigation,bool,const CefString& initiator,bool& disable) {
  disable=false;
  if(downloads_) return nullptr; // Chromium owns its privileged downloads WebUI resources.
#ifdef STARRYFISH_SHELL_SMOKE
  return cache::RequestHandler(cache_,cache_view_,resource_allowed_,[login=login_fixture_](CefRefPtr<CefRequest> request){return login?LoginMainFixture(request):DisplayRequestFixture(request);});
#else
  return cache::RequestHandler(cache_,cache_view_,resource_allowed_);
#endif
}
bool PageClient::OnBeforePopup(CefRefPtr<CefBrowser> browser,CefRefPtr<CefFrame> frame,int popup_id,const CefString& target,const CefString& name,WindowOpenDisposition disposition,
    bool gesture,const CefPopupFeatures&,CefWindowInfo&,CefRefPtr<CefClient>& client,CefBrowserSettings&,CefRefPtr<CefDictionaryValue>&,bool* no_access) {
#ifdef STARRYFISH_SHELL_SMOKE
  std::cout<<"SHELL diagnostic_bookmark_popup="<<tab_<<","<<gesture<<","<<frame->IsMain()<<","<<gbrowser::bookmark::IsWindowName<char>(name.ToString())<<","<<disposition<<std::endl;
#endif
  if(downloads_) {if(gesture && frame->IsMain() && DownloadsUrl(frame->GetURL())) owner_->OpenDownloadSource(target);return true;}
  if(gbrowser::bookmark::IsWindowName<char>(name.ToString())) {
    if(popup_) return true;
    const int id=owner_->PrepareBookmark(tab_,popup_id,browser,frame,target,gesture,client);
    if(!id) return true;
    *no_access=false;return false;
  }
  if(popup_ || !owner_->PrepareLogin(tab_,popup_id,browser,frame,target,gesture,client))return true;
  *no_access=false;return false;
}
bool PageClient::OnBeforeDownload(CefRefPtr<CefBrowser> browser,CefRefPtr<CefDownloadItem> item,const CefString& name,CefRefPtr<CefBeforeDownloadCallback>) {
  if(!owner_->DownloadAllowed(tab_,popup_)) return true;
  if(!PrepareDownloadPrompt(browser->GetHost()->GetRequestContext())) {owner_->DownloadUnavailable();return true;}
#ifdef STARRYFISH_SHELL_SMOKE
  if(!owner_->BeforeFixtureDownload(item,name)) return true;
#endif
  // CEF Continue uses the final path as the intermediate; retain Chrome's determiner.
  return false;
}
bool PageClient::OnOpenURLFromTab(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame> frame,const CefString& target,WindowOpenDisposition,bool gesture) {
  if(!downloads_) return false;
  if(gesture && frame->IsMain() && DownloadsUrl(frame->GetURL())) owner_->OpenDownloadSource(target);
  return true;
}
#ifdef STARRYFISH_SHELL_SMOKE
bool PageClient::OnFileDialog(CefRefPtr<CefBrowser>,FileDialogMode mode,const CefString&,const CefString&,const std::vector<CefString>&,const std::vector<CefString>&,const std::vector<CefString>&,CefRefPtr<CefFileDialogCallback> callback) {
  return owner_->FixtureDownloadDialog(mode,callback);
}
void PageClient::OnDownloadUpdated(CefRefPtr<CefBrowser>,CefRefPtr<CefDownloadItem> item,CefRefPtr<CefDownloadItemCallback> callback) {
  owner_->FixtureDownloadUpdated(item,callback);
}
#endif
bool PageClient::OnPreKeyEvent(CefRefPtr<CefBrowser> browser,const CefKeyEvent& event,CefEventHandle,bool*) {
  if(popup_ || tab_<=0) return false;
  if(event.type==KEYEVENT_RAWKEYDOWN) owner_->Input(tab_);
  return owner_->GameKey(tab_, browser, event) || owner_->Key(event);
}
void AuxiliaryClient::OnAfterCreated(CefRefPtr<CefBrowser> browser){owner_->BeginAuxiliary(browser,access_);}
void AuxiliaryClient::OnBeforeClose(CefRefPtr<CefBrowser> browser){owner_->AuxiliaryClosed(browser);}
bool AuxiliaryClient::OnBeforeBrowse(CefRefPtr<CefBrowser> browser,CefRefPtr<CefFrame> frame,CefRefPtr<CefRequest> request,bool,bool){
  return owner_->AuxiliaryNavigation(browser,frame,request->GetURL());
}
CefRefPtr<CefResourceRequestHandler> AuxiliaryClient::GetResourceRequestHandler(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,CefRefPtr<CefRequest> request,bool navigation,bool download,const CefString& initiator,bool& disable){
  disable=false;
  const bool method=request->GetMethod()=="GET";
  const auto source=initiator.ToString();
  return cache::RequestHandler(nullptr,nullptr,[access=access_,navigation,download,method,source](const std::string& url){
    return method && !download && access->allowed.load() &&
        (navigation?gbrowser::helper::WindowPage(access->page,url):(source==access->origin && access->Resource(url)));
  });
}
void AuxiliaryClient::OnLoadEnd(CefRefPtr<CefBrowser> browser,CefRefPtr<CefFrame> frame,int){if(frame->IsMain())owner_->AuxiliaryLoaded(browser);}
void AuxiliaryClient::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,TerminationStatus,int,const CefString&){owner_->AuxiliaryTerminated(browser);}
bool AuxiliaryClient::OnConsoleMessage(CefRefPtr<CefBrowser>,cef_log_severity_t,const CefString&,const CefString&,int){return true;}
bool AuxiliaryClient::OnBeforeDownload(CefRefPtr<CefBrowser> browser,CefRefPtr<CefDownloadItem> item,const CefString& name,CefRefPtr<CefBeforeDownloadCallback>){
  if(!owner_->AuxiliaryDownload(browser))return true;
  if(!PrepareDownloadPrompt(browser->GetHost()->GetRequestContext())){owner_->DownloadUnavailable();return true;}
#ifdef STARRYFISH_SHELL_SMOKE
  if(!owner_->BeforeFixtureDownload(item,name))return true;
#endif
  return false;
}
#ifdef STARRYFISH_SHELL_SMOKE
bool AuxiliaryClient::OnFileDialog(CefRefPtr<CefBrowser>,FileDialogMode mode,const CefString&,const CefString&,const std::vector<CefString>&,const std::vector<CefString>&,const std::vector<CefString>&,CefRefPtr<CefFileDialogCallback> callback){return owner_->FixtureDownloadDialog(mode,callback);}
void AuxiliaryClient::OnDownloadUpdated(CefRefPtr<CefBrowser>,CefRefPtr<CefDownloadItem> item,CefRefPtr<CefDownloadItemCallback> callback){owner_->FixtureDownloadUpdated(item,callback);}
#endif

bool ConfirmLeave(Shell* owner,bool reload,CefRefPtr<CefJSDialogCallback> callback) {
  NSAlert* alert=[[[NSAlert alloc] init] autorelease]; alert.messageText=reload?@"重新加载此页面？":@"离开此页面？";
  alert.informativeText=@"页面提示可能有未保存的内容。"; [alert addButtonWithTitle:@"继续"]; [alert addButtonWithTitle:@"留下"];
#ifdef STARRYFISH_SHELL_SMOKE
  owner->FixtureLeaveAlert(alert);
#endif
  const bool accepted=[alert runModal]==NSAlertFirstButtonReturn; if(!accepted) owner->CancelClose();
#ifdef STARRYFISH_SHELL_SMOKE
  owner->FixtureLeaveResult(accepted);
#endif
  callback->Continue(accepted,""); return true;
}
bool PageClient::OnBeforeUnloadDialog(CefRefPtr<CefBrowser>,const CefString&,bool reload,CefRefPtr<CefJSDialogCallback> callback){return ConfirmLeave(owner_,reload,callback);}
bool AuxiliaryClient::OnBeforeUnloadDialog(CefRefPtr<CefBrowser>,const CefString&,bool reload,CefRefPtr<CefJSDialogCallback> callback){return ConfirmLeave(owner_,reload,callback);}
class ShellApp : public CefApp, public CefBrowserProcessHandler {
 public:
  explicit ShellApp(ShellOptions options):options_(std::move(options)){}
  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override{return this;}
  CefRefPtr<CefClient> GetDefaultClient() override { return shell_ ? new AuxiliaryClient(shell_.get()) : nullptr; }
  void OnBeforeCommandLineProcessing(const CefString& process,CefRefPtr<CefCommandLine> command) override {
    if(!process.empty()) return;
    std::string extensions=options_.resources+"/zeroomega";
    const auto bundle=options_.scripts.Bundle();
    if(!bundle.empty())extensions+=","+options_.resources+"/"+bundle;
    for(const auto& path:options_.helper_sources)if(!path.empty())extensions+=","+path.string();
    command->AppendSwitchWithValue("load-extension",extensions);
    // Chromium's debugger infobar setting is process-wide. Limit this browser
    // to our checked list. Only the pinned Tarou tree gets the compact UI.
    if (options_.CompactTarouStatus()) {
      command->AppendSwitchWithValue("disable-extensions-except", extensions);
      command->AppendSwitch("silent-debugger-extension-api");
    }
    command->AppendSwitch("no-first-run"); command->AppendSwitch("no-default-browser-check");
    command->AppendSwitch("disable-component-update"); command->AppendSwitch("disable-background-networking");
#ifdef STARRYFISH_SHELL_SMOKE
    command->AppendSwitch("use-mock-keychain");
    command->AppendSwitchWithValue("host-resolver-rules","MAP fixture.starryfish.invalid 127.0.0.1, MAP * ~NOTFOUND, EXCLUDE 127.0.0.1");
#endif
  }
  void OnContextInitialized() override {
    if(!PrepareDownloadPrompt(CefRequestContext::GetGlobalContext())) {
      exit_code=2;if(!options_.smoke) Alert(@"无法启用下载保存提示，应用未能启动。");
      CefPostTask(TID_UI,base::BindOnce([]{CefQuitMessageLoop();}));return;
    }
    try { shell_=new Shell(options_); shell_->PrepareFirstTab(); CefWindow::CreateTopLevelWindow(shell_); }
    catch (...) {
      exit_code=2;
      // Context initialization can precede CefRunMessageLoop on macOS.
      CefPostTask(TID_UI,base::BindOnce([]{CefQuitMessageLoop();}));
    }
  }
 private:
  ShellOptions options_;
  CefRefPtr<Shell> shell_;
  IMPLEMENT_REFCOUNTING(ShellApp);
};
}
void DispatchShell(int command) { if(active) { try { active->CommandAction(command); } catch(...) { Alert(@"操作未完成，已有资料已保留。"); } } }
CefRefPtr<CefApp> MakeShell(ShellOptions options) { return new ShellApp(std::move(options)); }
void CloseShell() { if(active) active->CloseAll(false); }
bool ShellNativeEvent(void* event) { return active && active->NativeEvent((__bridge NSEvent*)event); }
bool ShellRestartRequested() { return restart_requested; }
std::shared_ptr<ExportRequest> TakeShellExport() { return std::move(requested_export); }
std::shared_ptr<PreparedUpdate> TakeShellUpdate() { return std::move(requested_update); }
bool ShellCleanupRequested() { return cleanup_requested; }
bool ShellCleanupCancellationRequested() { return cleanup_cancellation_requested; }
std::filesystem::path ShellCleanupRemnant() { return cleanup_remnant_requested; }
int ShellExitCode() { return exit_code; }
}
