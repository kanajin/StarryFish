#include "indexed_db_probe.h"
#include "indexed_db_scripts.h"
#include "bundled_extensions.h"
#import <Foundation/Foundation.h>
#include "include/base/cef_callback.h"
#include "include/cef_client.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_browser_view_delegate.h"
#include "include/views/cef_window.h"
#include "include/views/cef_window_delegate.h"
#include "include/wrapper/cef_closure_task.h"
#include <CommonCrypto/CommonDigest.h>
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {
int result=1;
CefRefPtr<CefBrowser> active;
std::vector<CefRefPtr<CefBrowser>> browsers;
bool closing=false;
bool experiment_active=false;
void Closed(CefRefPtr<CefBrowser> browser) {
  browsers.erase(std::remove_if(browsers.begin(),browsers.end(),[&](auto value) { return value->IsSame(browser); }),browsers.end());
  if (active && active->IsSame(browser)) active=nullptr;
  std::cout<<"IDB browser_count="<<browsers.size()<<std::endl;
  if (closing && browsers.empty()) CefQuitMessageLoop();
}
class Auxiliary : public CefClient,public CefLifeSpanHandler {
 public:
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override { browsers.push_back(browser); std::cout<<"IDB extra_browser=1"<<std::endl; if (closing) browser->GetHost()->CloseBrowser(true); }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override { Closed(browser); }
 private: IMPLEMENT_REFCOUNTING(Auxiliary);
};
void Need(bool value) { if (!value) throw starryfish::mac::StorageFailure(); }
std::string Digest(const std::string& bytes) {
  unsigned char digest[32]; CC_SHA256(bytes.data(),static_cast<CC_LONG>(bytes.size()),digest);
  constexpr char hex[]="0123456789abcdef"; std::string result;
  for (auto byte:digest) { result+=hex[byte>>4]; result+=hex[byte&15]; } return result;
}
void WriteLogicalImage(const starryfish::mac::PrivateDirectory& root,const std::string& bytes) {
  Need(!bytes.empty() && bytes.size()<=16*1024*1024); root.Verify();
  struct File { int fd; ~File() { if (fd>=0) close(fd); } } output{openat(root.fd(),"zeroomega-logical-image",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600)};
  Need(output.fd>=0); struct stat before{},after{},named{};
  Need(!fstat(output.fd,&before) && S_ISREG(before.st_mode) && before.st_uid==getuid() && before.st_nlink==1 && !(before.st_mode&077) && before.st_size==0);
  size_t at=0; while (at<bytes.size()) { const auto count=write(output.fd,bytes.data()+at,bytes.size()-at); if (count<0 && errno==EINTR) continue; Need(count>0); at+=count; }
  Need(!fsync(output.fd) && !fsync(root.fd()) && !fstat(output.fd,&after) && !fstatat(root.fd(),"zeroomega-logical-image",&named,AT_SYMLINK_NOFOLLOW));
  Need(after.st_dev==before.st_dev && after.st_ino==before.st_ino && after.st_uid==before.st_uid && after.st_mode==before.st_mode && after.st_nlink==1 && after.st_size==static_cast<off_t>(bytes.size()) &&
      named.st_dev==after.st_dev && named.st_ino==after.st_ino && named.st_size==after.st_size && named.st_mode==after.st_mode && named.st_nlink==1);
  root.Verify();
}
std::string Identity(const std::string& bytes) {
  unsigned char digest[32]; CC_SHA256(bytes.data(),static_cast<CC_LONG>(bytes.size()),digest);
  std::string id; for (int i=0;i<16;++i) { id+='a'+(digest[i]>>4); id+='a'+(digest[i]&15); } return id;
}
std::string BlobDigest() {
  const auto bytes=std::string(300000,'q')+std::string("blob-tail\0",10);
  unsigned char digest[32]; CC_SHA256(bytes.data(),static_cast<CC_LONG>(bytes.size()),digest);
  constexpr char hex[]="0123456789abcdef"; std::string encoded;
  for (auto byte : digest) { encoded+=hex[byte>>4]; encoded+=hex[byte&15]; } return encoded;
}
class Client : public CefClient,public CefLifeSpanHandler,public CefLoadHandler,public CefDevToolsMessageObserver {
 public:
  Client(std::string id,int starts,std::shared_ptr<starryfish::mac::PrivateDirectory> root,std::string phase,std::string image,int proxy_port)
      :id_(std::move(id)),expected_(starts),root_(std::move(root)),phase_(std::move(phase)),image_(std::move(image)),proxy_port_(proxy_port) {}
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    active=browser; browsers.push_back(browser); registration_=browser->GetHost()->AddDevToolsMessageObserver(this);
    CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<Client> self) { self->Send(1,"IndexedDB.enable",CefDictionaryValue::Create()); },CefRefPtr<Client>(this)));
    CefPostDelayedTask(TID_UI,base::BindOnce([] { CloseIndexedDbProbe(); }),15000);
  }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override { registration_=nullptr; std::cout<<"IDB primary_closed=1"<<std::endl; Closed(browser); }
  void OnLoadEnd(CefRefPtr<CefBrowser>,CefRefPtr<CefFrame> frame,int status) override {
    const auto url=frame->GetURL().ToString();
    if (!frame->IsMain() || started_ || status!=200 || (url!=Page() && !(Component() && url.rfind(Page()+"#",0)==0))) return;
    started_=true; Names();
  }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>,int message,bool success,const void* data,size_t size) override {
    if (message!=pending_) return;
    std::string bytes; if (data && size<=(expected_==-1 ? 64*1024*1024 : 65536)) bytes.assign(static_cast<const char*>(data),size); else success=false;
    const auto stage=stage_; pending_=0;
    CefPostTask(TID_UI,base::BindOnce([](CefRefPtr<Client> self,int stage,bool success,std::string bytes) { self->Reply(stage,success,bytes); },CefRefPtr<Client>(this),stage,success,std::move(bytes)));
  }
 private:
  bool Component() const { return phase_=="omega-component" || phase_=="omega-component-resume"; }
  std::string Page() const { return "chrome-extension://"+id_+(Component() ? "/options.html" : "/probe.html"); }
  CefRefPtr<CefDictionaryValue> Origin() { auto args=CefDictionaryValue::Create(); args->SetString("securityOrigin","chrome-extension://"+id_); return args; }
  void Send(int stage,const char* method,CefRefPtr<CefDictionaryValue> args) {
    if (!active) return; stage_=stage; pending_=++next_;
    if (!active->GetHost()->ExecuteDevToolsMethod(pending_,method,args)) Fail();
  }
  void Fail() { result=1; std::cout<<"IDB check=0\nIDB failed_stage="<<stage_<<std::endl; CloseIndexedDbProbe(); }
  void Names() { Send(3,"IndexedDB.requestDatabaseNames",Origin()); }
  void Rows() { auto args=Origin(); args->SetString("databaseName","sf-idb"); args->SetString("objectStoreName","records"); args->SetInt("skipCount",0); args->SetInt("pageSize",10); Send(5,"IndexedDB.requestData",args); }
  void Retry(bool names) {
    if (++attempts_>50) { Fail(); return; }
    CefPostDelayedTask(TID_UI,base::BindOnce([](CefRefPtr<Client> self,bool names) { if (names) self->Names(); else self->Rows(); },CefRefPtr<Client>(this),names),100);
  }
  void Reply(int stage,bool success,const std::string& bytes) {
    if (!active) return;
    auto value=CefParseJSON(bytes,JSON_PARSER_RFC);
    auto reply=value && value->GetType()==VTYPE_DICTIONARY ? value->GetDictionary() : nullptr;
    if (stage==1) { if (!success) { Fail(); return; } Send(2,"IndexedDB.requestDatabaseNames",Origin()); return; }
    if (stage==2) {
      auto error=reply && reply->GetType("error")==VTYPE_DICTIONARY ? reply->GetDictionary("error") : reply;
      if (success || !error || error->GetInt("code")!=-32000 || error->GetString("message")!="No document for given frame found") { Fail(); return; }
      std::cout<<"IDB foreign_frame_rejected=1"<<std::endl; active->GetMainFrame()->LoadURL(Page()); return;
    }
    if (!success || !reply) { if (stage==3) Retry(true); else Fail(); return; }
    if (stage==3) {
      auto names=reply->GetList("databaseNames");
      if (Component()) {
        auto args=CefDictionaryValue::Create(); args->SetBool("returnByValue",true); args->SetBool("awaitPromise",true);
        args->SetString("expression",std::string("(async()=>{'use strict';const module=undefined;")+kZeroOmegaIdbFixture+";return await ZeroOmegaIdb.component("+std::to_string(proxy_port_)+");})()");
        Send(10,"Runtime.evaluate",args); return;
      }
      if (expected_==-1) {
        std::vector<std::string> found; if (names) for (size_t i=0;i<names->GetSize();++i) found.push_back(names->GetString(i));
        std::sort(found.begin(),found.end()); std::cout<<"IDB omega_database_count="<<found.size()<<std::endl;
        if (phase_=="indexed-omega-restore" && !rebuilt_) {
          if (!names || !found.empty()) { Fail(); return; }
          auto literal=CefValue::Create(); literal->SetString(image_);
          auto args=CefDictionaryValue::Create(); args->SetBool("returnByValue",true); args->SetBool("awaitPromise",true);
          args->SetString("expression",std::string("(async()=>{'use strict';const module=undefined;")+kZeroOmegaIdbFixture+";return await ZeroOmegaIdb.restore("+CefWriteJSON(literal,JSON_WRITER_DEFAULT).ToString()+");})()");
          Send(9,"Runtime.evaluate",args); return;
        }
        if (found!=std::vector<std::string>{"keyval-store","log-store","sync-store"}) { Fail(); return; }
        std::cout<<"IDB names=1"<<std::endl;
        auto args=CefDictionaryValue::Create(); args->SetBool("returnByValue",true); args->SetBool("awaitPromise",true);
        args->SetString("expression",std::string("(async()=>{'use strict';const module=undefined;")+kZeroOmegaIdbFixture+";return await ZeroOmegaIdb.read();})()");
        Send(8,"Runtime.evaluate",args); return;
      }
      if (!names || names->GetSize()!=1 || names->GetString(0)!="sf-idb") { Retry(true); return; }
      std::cout<<"IDB names=1"<<std::endl; auto args=Origin(); args->SetString("databaseName","sf-idb"); Send(4,"IndexedDB.requestDatabase",args); return;
    }
    if (stage==4) {
      auto db=reply->GetDictionary("databaseWithObjectStores"); auto stores=db ? db->GetList("objectStores") : nullptr;
      auto store=stores && stores->GetSize()==1 ? stores->GetDictionary(0) : nullptr;
      auto key=store ? store->GetDictionary("keyPath") : nullptr; auto indexes=store ? store->GetList("indexes") : nullptr;
      auto index=indexes && indexes->GetSize()==1 ? indexes->GetDictionary(0) : nullptr;
      auto index_key=index ? index->GetDictionary("keyPath") : nullptr;
      const double version=db ? (db->GetType("version")==VTYPE_INT ? db->GetInt("version") : db->GetDouble("version")) : 0;
      if (!db || db->GetString("name")!="sf-idb" || version!=1 || !store || store->GetString("name")!="records" ||
          store->GetBool("autoIncrement") || !key || key->GetString("type")!="null" || !index || index->GetString("name")!="byTag" ||
          index->GetBool("unique") || index->GetBool("multiEntry") || !index_key || index_key->GetString("type")!="string" || index_key->GetString("string")!="tag") { Fail(); return; }
      std::cout<<"IDB schema=1"<<std::endl; Rows(); return;
    }
    if (stage==5) {
      auto rows=reply->GetList("objectStoreDataEntries"); if (!rows || rows->GetSize()!=2 || reply->GetBool("hasMore")) { Retry(false); return; }
      bool starts=false; std::string object;
      for (size_t i=0;i<rows->GetSize();++i) {
        auto entry=rows->GetDictionary(i); auto key=entry ? entry->GetDictionary("key") : nullptr;
        auto primary=entry ? entry->GetDictionary("primaryKey") : nullptr; auto data=entry ? entry->GetDictionary("value") : nullptr;
        if (!key || !primary || !data || key->GetString("type")!="string" || primary->GetString("type")!="string" || key->GetString("value")!=primary->GetString("value")) { Fail(); return; }
        const auto name=key->GetString("value").ToString();
        if (name=="starts") { if (starts || data->GetType("value")!=VTYPE_INT || data->GetInt("value")!=expected_) { Retry(false); return; } starts=true; }
        else if (name==std::string("record\0key",10) && object.empty() && data->GetString("type")=="object") object=data->GetString("objectId");
        else { Fail(); return; }
      }
      if (!starts || object.empty() || object.size()>256) { Fail(); return; }
      std::cout<<"IDB rows=1\nIDB starts="<<expected_<<std::endl;
      auto args=CefDictionaryValue::Create(); args->SetString("objectId",object); args->SetBool("returnByValue",true); args->SetBool("awaitPromise",true);
      args->SetString("functionDeclaration",R"js(async function(){const b=await this.blob.arrayBuffer();return {tag:this.tag,payload:this.payload,bytes:Array.from(new Uint8Array(this.buffer)),blobType:this.blob.type,blobSize:b.byteLength,blobHash:Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',b)),x=>x.toString(16).padStart(2,'0')).join('')};})js");
      Send(6,"Runtime.callFunctionOn",args); return;
    }
    if (stage==6) {
      auto object=reply->GetDictionary("result"); auto data=object ? object->GetDictionary("value") : nullptr;
      auto payload=data ? data->GetDictionary("payload") : nullptr; auto nested=payload ? payload->GetList("nested") : nullptr;
      auto buffer=data ? data->GetList("bytes") : nullptr;
      if (reply->HasKey("exceptionDetails") || !data || data->GetString("tag")!="payload" || !payload || payload->GetString("unicode")!="中文🍀" ||
          payload->GetString("nul").ToString()!=std::string("a\0b",3) || !nested || nested->GetSize()!=4 || !nested->GetBool(0) || nested->GetType(1)!=VTYPE_NULL ||
          nested->GetDouble(2)!=1.5 || nested->GetType(3)!=VTYPE_LIST || nested->GetList(3)->GetSize()!=0 || !buffer || buffer->GetSize()!=4 ||
          buffer->GetInt(0)!=0 || buffer->GetInt(1)!=1 || buffer->GetInt(2)!=128 || buffer->GetInt(3)!=255 || data->GetString("blobType")!="application/octet-stream" ||
          data->GetInt("blobSize")!=300010 || data->GetString("blobHash")!=BlobDigest()) { Fail(); return; }
      std::cout<<"IDB values=1\nIDB blob=1"<<std::endl;
      // The agent retains row objects and Blob handles in its object group.
      Send(7,"IndexedDB.disable",CefDictionaryValue::Create()); return;
    }
    if (stage==7) {
      std::cout<<"IDB handles_released=1\nIDB check=1"<<std::endl; result=0;
      CefPostDelayedTask(TID_UI,base::BindOnce([] { CloseIndexedDbProbe(); }),100);
    }
    if (stage==8) {
      const auto object=reply->GetDictionary("result"); const auto data=object ? object->GetDictionary("value") : nullptr;
      const auto schema=data ? data->GetList("schema") : nullptr; const auto hash=data ? data->GetString("hash").ToString() : std::string();
      const std::pair<const char*,const char*> expected[]={{"keyval-store","keyval"},{"log-store","log-store"},{"sync-store","sync"}};
      if (reply->HasKey("exceptionDetails") || !data || !schema || schema->GetSize()!=3 || !data->GetBool("direct") || !data->GetBool("stringValues") ||
          hash.size()!=64 || hash.find_first_not_of("0123456789abcdef")!=hash.npos) { Fail(); return; }
      for (size_t i=0;i<3;++i) {
        const auto row=schema->GetDictionary(i);
        if (!row || row->GetString("name")!=expected[i].first || row->GetString("store")!=expected[i].second ||
            row->GetType("rows")!=VTYPE_INT || row->GetInt("rows")<0 || row->GetInt("rows")>65536 || (i==0 && row->GetInt("rows")!=1)) { Fail(); return; }
        std::cout<<"IDB omega_rows_"<<i<<'='<<row->GetInt("rows")<<std::endl;
      }
      const auto image=data->GetString("image").ToString();
      try {
        Need(!image.empty() && image.size()<=16*1024*1024 && Digest(image)==hash);
        if (phase_=="indexed-omega-copy") WriteLogicalImage(*root_,image);
        else Need(image==image_);
      } catch (...) { Fail(); return; }
      std::cout<<"IDB schema=1\nIDB rows=1\nIDB values=1\nIDB omega_state=1\nIDB omega_image_verified=1\nIDB omega_hash="<<hash<<std::endl;
      Send(7,"IndexedDB.disable",CefDictionaryValue::Create()); return;
    }
    if (stage==9) {
      const auto object=reply->GetDictionary("result"),data=object ? object->GetDictionary("value") : nullptr;
      if (reply->HasKey("exceptionDetails") || !data || !data->GetBool("restored")) { Fail(); return; }
      rebuilt_=true; std::cout<<"IDB omega_logical_rebuilt=1"<<std::endl; Names(); return;
    }
    if (stage==10) {
      const auto object=reply->GetDictionary("result"),data=object ? object->GetDictionary("value") : nullptr;
      if (reply->HasKey("exceptionDetails") || !data) { Fail(); return; }
      if (!data->GetBool("ready")) {
        std::cout<<"IDB component_wait_version="<<data->GetBool("version")<<"\nIDB component_wait_storage="<<data->GetBool("storage")
          <<"\nIDB component_wait_configuration="<<data->GetBool("configuration")<<"\nIDB component_wait_state="<<data->GetBool("state")<<std::endl;
        Retry(true); return;
      }
      for (const char* field:{"version","storage","configuration","state","applied","directRestored"}) {
        if (!data->GetBool(field)) { Fail(); return; }
        std::cout<<"IDB component_"<<field<<"=1"<<std::endl;
      }
      Send(7,"IndexedDB.disable",CefDictionaryValue::Create()); return;
    }
  }
  const std::string id_; const int expected_;
  const std::shared_ptr<starryfish::mac::PrivateDirectory> root_;
  const std::string phase_,image_;
  const int proxy_port_;
  CefRefPtr<CefRegistration> registration_;
  int stage_=0,next_=0,pending_=0,attempts_=0; bool started_=false,rebuilt_=false;
  IMPLEMENT_REFCOUNTING(Client);
};
class View : public CefBrowserViewDelegate { public: cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; } private: IMPLEMENT_REFCOUNTING(View); };
class Window : public CefWindowDelegate {
 public:
  explicit Window(CefRefPtr<CefBrowserView> view):view_(view) {}
  void OnWindowCreated(CefRefPtr<CefWindow> window) override { window->AddChildView(view_); window->SetSize(CefSize(640,480)); window->SetTitle("StarryFish synthetic IndexedDB read experiment"); window->Show(); }
  bool CanClose(CefRefPtr<CefWindow>) override { auto browser=view_->GetBrowser(); return !browser || browser->GetHost()->TryCloseBrowser(); }
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_CHROME; }
 private: CefRefPtr<CefBrowserView> view_; IMPLEMENT_REFCOUNTING(Window);
};
class App : public CefApp,public CefBrowserProcessHandler {
 public:
  App(std::string extension,std::string id,int starts,std::shared_ptr<starryfish::mac::PrivateDirectory> root,std::string phase,std::string image,int proxy_port)
      :extension_(std::move(extension)),id_(std::move(id)),starts_(starts),root_(std::move(root)),phase_(std::move(phase)),image_(std::move(image)),proxy_port_(proxy_port) {}
  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }
  CefRefPtr<CefClient> GetDefaultClient() override { return new Auxiliary; }
  void OnBeforeCommandLineProcessing(const CefString& process,CefRefPtr<CefCommandLine> command) override {
    if (!process.empty()) return; command->AppendSwitch("use-mock-keychain"); command->AppendSwitchWithValue("load-extension",extension_);
    command->AppendSwitch("disable-background-networking"); command->AppendSwitch("no-first-run"); command->AppendSwitch("no-default-browser-check");
    command->AppendSwitch("disable-component-update"); command->AppendSwitchWithValue("host-resolver-rules","MAP * ~NOTFOUND, EXCLUDE 127.0.0.1");
  }
  void OnContextInitialized() override {
    auto view=CefBrowserView::CreateBrowserView(new Client(id_,starts_,root_,phase_,image_,proxy_port_),"about:blank",CefBrowserSettings(),nullptr,nullptr,new View);
    CefWindow::CreateTopLevelWindow(new Window(view));
  }
 private: const std::string extension_,id_; const int starts_;
  const std::shared_ptr<starryfish::mac::PrivateDirectory> root_; const std::string phase_,image_; const int proxy_port_; IMPLEMENT_REFCOUNTING(App);
};
}
std::string PrepareIndexedDbFixture(const starryfish::mac::PrivateDirectory& root,const std::string& port,const std::string& phase) {
  const bool omega=phase.starts_with("indexed-omega-");
  const bool copy=phase=="indexed-copy" || omega,resume=phase=="indexed-resume" || phase=="indexed-omega-verify";
  auto source=(root.path()/"IndexedExtension").string();
  if (omega) Need(root.Read("source-extension-key",4096)==starryfish::mac::kZeroOmegaKey);
  else if (copy) { const auto original=root.Read("source-extension-path",4096); Need(original && !original->empty() && original->find('\0')==original->npos); source=*original;
    Need(std::filesystem::path(source).is_absolute() && std::filesystem::path(source).filename()=="IndexedExtension"); }
  if (!resume) root.CreateChild("IndexedExtension"); starryfish::mac::PrivateDirectory extension(root.path()/"IndexedExtension");
  std::string manifest="{\"manifest_version\":3,\"name\":\"StarryFish synthetic IndexedDB\",\"version\":\"1.0\"";
  if (copy) {
    // Preparation runs before CefInitialize; use the system codec here.
    NSData* bytes=[NSData dataWithBytes:source.data() length:source.size()];
    NSString* encoded=[bytes base64EncodedStringWithOptions:0]; Need(encoded!=nil);
    manifest+=",\"key\":\""+(omega ? std::string(starryfish::mac::kZeroOmegaKey) : std::string(encoded.UTF8String))+"\"";
  }
  else manifest+=",\"host_permissions\":[\"http://127.0.0.1/*\"],\"background\":{\"service_worker\":\"worker.js\"}";
  manifest+="}\n";
  const std::string worker=R"js(const open=indexedDB.open('sf-idb',1);open.onupgradeneeded=()=>{const s=open.result.createObjectStore('records');s.createIndex('byTag','tag');};open.onsuccess=()=>{const db=open.result,tx=db.transaction('records','readwrite'),store=tx.objectStore('records'),old=store.get('starts');old.onsuccess=()=>{store.put((old.result||0)+1,'starts');store.put({tag:'payload',payload:{unicode:'中文🍀',nul:'a\0b',nested:[true,null,1.5,[]]},buffer:new Uint8Array([0,1,128,255]).buffer,blob:new Blob(['q'.repeat(300000),'blob-tail\0'],{type:'application/octet-stream'})},'record\0key');};tx.oncomplete=()=>{db.close();fetch('http://127.0.0.1:)js"+port+"/seed-ready');};};\n";
  const std::pair<std::string,std::string> files[]={{"manifest.json",manifest},{"probe.html","<!doctype html><title>Synthetic IndexedDB read</title>\n"}};
  for (const auto& [name,bytes]:files) { if (resume) Need(extension.Read(name)==bytes); else extension.CreateFile(name,bytes); }
  if (!copy) { if (resume) Need(extension.Read("worker.js")==worker); else extension.CreateFile("worker.js",worker); }
  Need(extension.Entries().size()==(copy ? 2u : 3u)); return omega ? starryfish::mac::kZeroOmegaId : Identity(source);
}
CefRefPtr<CefApp> MakeIndexedDbProbe(const std::string& extension,const std::string& id,int starts,
    std::shared_ptr<starryfish::mac::PrivateDirectory> root,const std::string& phase) {
  std::string image;
  if (phase=="indexed-omega-restore" || phase=="indexed-omega-verify") { const auto input=root->Read("zeroomega-logical-image",16*1024*1024); Need(input && !input->empty()); image=*input; }
  int port=0;
  if (phase=="omega-component" || phase=="omega-component-resume") {
    const auto number=root->Read("expected-proxy-port",5); Need(number && !number->empty() && number->find_first_not_of("0123456789")==number->npos);
    port=std::stoi(*number); Need(port>1024 && port<=65535);
  }
  experiment_active=true; return new App(extension,id,starts,std::move(root),phase,std::move(image),port);
}
void CloseIndexedDbProbe() {
  if (!experiment_active) return;
  closing=true; std::cout<<"IDB close_requested=1"<<std::endl;
  const auto copy=browsers; for (auto browser:copy) browser->GetHost()->CloseBrowser(true);
  if (browsers.empty()) CefQuitMessageLoop();
}
int IndexedDbProbeExitCode() { return result; }
