#import <Foundation/Foundation.h>
#include "helper_download.h"
#include "component_store.h"
#include <iostream>
#include <limits>
using namespace starryfish::mac;
void Need(bool value){if(!value)throw std::runtime_error("helper download check failed");}
int main(int argc,char** argv){
  @autoreleasepool {try{
    if(argc==3 && std::string(argv[1])=="--latest"){
      auto root=std::make_shared<PrivateDirectory>(argv[2]);Need(root->Empty());ComponentStore store(root);
      const auto downloaded=DownloadLatestHelpers();store.PrepareArchiveBytes(downloaded.archives,downloaded.source_record);
      Need(store.pending() && store.CurrentPaths()[0].empty());
      store.ApplyPendingBeforeBrowserStart();HelperAssets assets;const auto paths=store.CurrentPaths(&assets);
      Need(!store.pending() && !paths[0].empty() && assets[0].count("src/views/popup/main.html") && assets[1].count("src/panel/index.html"));
      std::cout<<"PASS latest pair fetched and committed in isolated storage\n";return 0;
    }
    if(argc!=1)return 2;
    for(const auto* url:{"https://github.com/a/b.zip","https://codeload.github.com/a/b/zip/123","https://release-assets.githubusercontent.com/file?token=synthetic","https://objects.githubusercontent.com:443/file"})Need(HelperDownloadURL(url));
    for(const auto* url:{"","https:github.com/file","http://github.com/file","https://api.github.com/file","https://github.com.evil.invalid/file","https://github.com:444/file","https://user@github.com/file","https://@github.com/file","https://github.com/file#","https://github.com/file#x","https://127.0.0.1/file","https://github.com\\@evil.invalid/file","https://github.com/file\n"})Need(!HelperDownloadURL(url));
    Need(HelperMetadataURL("https://api.github.com/repos/a/b/releases/latest"));
    for(const auto* url:{"https://github.com/a/b","http://api.github.com/a","https://api.github.com.evil.invalid/a","https://user@api.github.com/a","https://api.github.com:444/a","https://api.github.com/a#x"})Need(!HelperMetadataURL(url));
    Need(HelperDownloadRedirect("https://api.github.com/a","https://api.github.com/b") && HelperDownloadRedirect("https://github.com/a","https://codeload.github.com/b"));
    Need(!HelperDownloadRedirect("https://api.github.com/a","https://github.com/b") && !HelperDownloadRedirect("https://github.com/a","https://api.github.com/b"));
    Need(!HelperDownloadURL("https://github.com/"+std::string(8192,'x')));
    Need(HelperDownloadResponse(200,-1,"") && HelperDownloadResponse(200,kHelperDownloadLimit,"IDENTITY"));
    for(int status:{0,204,301,302,307,404,500})Need(!HelperDownloadResponse(status,100,""));
    Need(!HelperDownloadResponse(200,-2,"") && !HelperDownloadResponse(200,kHelperDownloadLimit+1,"identity"));
    for(const auto* encoding:{"gzip","br","identity,gzip","identity "})Need(!HelperDownloadResponse(200,100,encoding));
    Need(HelperDownloadChunk(0,kHelperDownloadLimit) && HelperDownloadChunk(kHelperDownloadLimit,0));
    Need(!HelperDownloadChunk(kHelperDownloadLimit,1) && !HelperDownloadChunk(kHelperDownloadLimit+1,0) && !HelperDownloadChunk(1,std::numeric_limits<size_t>::max()));
    Need(HelperDownloadResponse(200,1024*1024,"",1024*1024) && !HelperDownloadResponse(200,1024*1024+1,"",1024*1024));
    Need(HelperDownloadChunk(1024*1024-1,1,1024*1024) && !HelperDownloadChunk(1024*1024,1,1024*1024));
    std::cout<<"PASS helper HTTPS origins, response and actual body budgets\n";return 0;
  }catch(...){std::cerr<<"FAIL helper download verification\n";return 1;}}
}
