#import <Foundation/Foundation.h>
#include "checked_json.h"
#include "helper_download.h"
#include "component_store.h"
#include <fstream>
#include <iostream>
using namespace starryfish::mac;
void Need(bool value){if(!value)throw std::runtime_error("source check failed");}
std::string Text(id value){Need([value isKindOfClass:[NSString class]]);NSData* data=[value dataUsingEncoding:NSUTF8StringEncoding];return {static_cast<const char*>(data.bytes),data.length};}
NSString* String(const std::string& value){return [NSString stringWithUTF8String:value.c_str()];}
int main(int argc,char** argv){
  @autoreleasepool {try{
    if(argc!=3 && argc!=4)return 2;
    std::ifstream input(argv[1],std::ios::binary);std::string raw((std::istreambuf_iterator<char>(input)),{});Need(raw.size()<=1024*1024);
    id steps=CheckedJson(raw,1024*1024);Need([steps isKindOfClass:[NSArray class]] && [steps count]<=8);size_t at=0;
    HelperFetch fetch=[&](const std::string& url,size_t limit){
      Need(at<[steps count]);id step=steps[at++];Need([step isKindOfClass:[NSDictionary class]] && url==Text(step[@"url"]) && limit==[step[@"limit"] unsignedLongLongValue]);
      const int status=[step[@"status"] intValue];if(status!=200)throw HelperHttpStatus(status);
      if(step[@"repeat"]){const size_t count=[step[@"repeat"] unsignedLongLongValue];Need(count<=1024*1024+1);return std::string(count,'x');}
      if(step[@"file"])return ReadHelperArchive(Text(step[@"file"]));
      return Text(step[@"body"]);
    };
    const std::string mode=argv[2];id output=nil;
    if(mode=="preview"){
      Need(argc==3);
      const auto preview=LatestMacPreview(fetch);Need(at==[steps count]);
      output=@{@"stamp":String(preview.stamp),@"page":String(preview.page)};
    }else if(mode=="update"){
      Need(argc==4);
      auto root=std::make_shared<PrivateDirectory>(argv[3]);ComponentStore store(root);
      const auto downloaded=DownloadLatestHelpers(fetch,store.InstalledTarouVersion());
      Need(at==[steps count] && downloaded.archives[1].empty());
      if(downloaded.archives[0].empty()){Need(!store.pending());output=@{@"current":@YES};}
      else{
        store.PrepareTarouUpdate(downloaded.archives[0],downloaded.source_record);
        Need(store.pending());output=CheckedJson(downloaded.source_record,16384);
      }
    }else if(mode=="download" || mode=="prepare"){
      Need(argc==4);const auto downloaded=DownloadLatestHelpers(fetch);Need(at==[steps count]);
      auto root=std::make_shared<PrivateDirectory>(argv[3]);ComponentStore store(root);
      store.PrepareArchiveBytes(downloaded.archives,downloaded.source_record);
      if(mode=="prepare")Need(store.pending());
      if(mode=="download"){store.ApplyPendingBeforeBrowserStart();Need(!store.pending() && !store.CurrentPaths()[0].empty());}
      output=CheckedJson(downloaded.source_record,16384);
    }else{
      Need(argc==3 && (mode=="tarou" || mode=="arcarum-dungeon"));
      const auto source=ResolveHelperSource(mode=="tarou"?HelperRole::Tarou:HelperRole::Arcarum,fetch);Need(at==[steps count]);
      output=@{@"repository":String(source.repository),@"kind":String(source.kind),@"tag":String(source.tag),@"commit":String(source.commit),
          @"url":String(source.url),@"sha256":String(source.sha256),@"size":@(source.size)};
    }
    auto bytes=[NSJSONSerialization dataWithJSONObject:output options:NSJSONWritingSortedKeys error:nil];Need(bytes);
    std::cout.write(static_cast<const char*>(bytes.bytes),bytes.length);std::cout<<'\n';return 0;
  }catch(...){std::cout<<"REJECTED\n";return 1;}}
}
