#pragma once
#include "include/cef_client.h"
#include "include/cef_devtools_message_observer.h"
#include <functional>
#include <memory>
namespace starryfish::cef {
struct LoginAccess;
struct LoginCallbacks {
#ifdef STARRYFISH_SHELL_SMOKE
  bool synthetic=false;
#endif
  std::function<bool()> source_current;
  std::function<void(CefRefPtr<CefBrowser>,bool)> created,closed;
  std::function<bool(bool,CefRefPtr<CefJSDialogCallback>)> before_unload;
};
class LoginClient : public CefClient,public CefLifeSpanHandler,public CefRequestHandler,
    public CefLoadHandler,public CefDisplayHandler,public CefDownloadHandler,public CefJSDialogHandler {
 public:
  LoginClient(CefRefPtr<CefBrowser> source,std::string initial,LoginCallbacks callbacks);
  // UI only. Invalidation cannot grant access again if creation completes late.
  void Invalidate();
  void SourceNavigation();
  CefRefPtr<CefBrowser> browser()const{return browser_;}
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
  bool OnBeforePopup(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame>,int,const CefString&,const CefString&,CefLifeSpanHandler::WindowOpenDisposition,bool,const CefPopupFeatures&,CefWindowInfo&,CefRefPtr<CefClient>&,CefBrowserSettings&,CefRefPtr<CefDictionaryValue>&,bool*)override{return true;}
  bool OnBeforeDownload(CefRefPtr<CefBrowser>,CefRefPtr<CefDownloadItem>,const CefString&,CefRefPtr<CefBeforeDownloadCallback>)override{return true;}
  bool OnConsoleMessage(CefRefPtr<CefBrowser>,cef_log_severity_t,const CefString&,const CefString&,int)override{return true;}
  bool OnBeforeUnloadDialog(CefRefPtr<CefBrowser>,const CefString&,bool,CefRefPtr<CefJSDialogCallback>)override;
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser>,TerminationStatus,int,const CefString&)override;
 private:
  CefRefPtr<CefBrowser> source_,browser_;
  std::string source_frame_,source_url_;
  std::shared_ptr<LoginAccess> access_;
  LoginCallbacks callbacks_;
  bool live_=true,resume_=true;
  IMPLEMENT_REFCOUNTING(LoginClient);
};
class LoginChannelProbe : public CefDevToolsMessageObserver {
 public:
  static CefRefPtr<LoginChannelProbe> Start(CefRefPtr<CefBrowser>,std::function<bool()> current,std::function<void(bool)> reply);
  void Cancel();
  void OnDevToolsAgentDetached(CefRefPtr<CefBrowser>)override;
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>,int,bool,const void*,size_t)override;
 private:
  LoginChannelProbe(CefRefPtr<CefBrowser>,std::function<bool()>,std::function<void(bool)>);
  void Begin();void Result(int,bool,const std::string&);void Finish(bool);
  CefRefPtr<CefBrowser> browser_;CefRefPtr<CefRegistration> registration_;
  std::string frame_,url_;int pending_=0;bool complete_=false;
  std::function<bool()> current_;std::function<void(bool)> reply_;
  IMPLEMENT_REFCOUNTING(LoginChannelProbe);
};
}
