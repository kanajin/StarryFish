#include "extension_version.h"
#include "update_asset.h"
#import <Foundation/Foundation.h>
#include "helper_download.h"
#include "checked_json.h"
#include <algorithm>
#include <regex>

namespace starryfish::mac {
namespace {
void Need(bool value){if(!value)throw std::runtime_error("Helper upstream identity or package rejected");}
std::string Text(id value){Need([value isKindOfClass:[NSString class]]);auto data=[value dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];Need(data);return {static_cast<const char*>(data.bytes),data.length};}
NSString* String(const std::string& value){auto text=[[[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding] autorelease];Need(text);return text;}
NSDictionary* Object(id value){Need([value isKindOfClass:[NSDictionary class]]);return value;}
int64_t Integer(id value){Need([value isKindOfClass:[NSNumber class]] && CFGetTypeID((__bridge CFTypeRef)value)!=CFBooleanGetTypeID() && !CFNumberIsFloatType((__bridge CFNumberRef)value));return [value longLongValue];}
bool False(id value){return value && CFGetTypeID((__bridge CFTypeRef)value)==CFBooleanGetTypeID() && ![value boolValue];}
bool Match(const std::string& value,const std::string& expression,bool insensitive=false){return std::regex_match(value,std::regex(expression,insensitive?std::regex::ECMAScript|std::regex::icase:std::regex::ECMAScript));}
std::string Repository(HelperRole role){Need(role==HelperRole::Tarou || role==HelperRole::Arcarum);return role==HelperRole::Tarou?"Waaatanuki/Chrome-Extension-Tarou":"Aureth/arcarumDungeon";}
NSDictionary* Metadata(const std::string& url,const HelperFetch& fetch){return Object(CheckedJson(fetch(url,1024*1024),1024*1024));}
std::string Escape(const std::string& text){
  std::string result;for(unsigned char c:text){if((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-' || c=='_' || c=='.' || c=='~')result+=c;
    else {result+='%';result+="0123456789ABCDEF"[c>>4];result+="0123456789ABCDEF"[c&15];}}
  return result;
}
HelperSource Snapshot(const std::string& repository,const HelperFetch& fetch){
  const auto api="https://api.github.com/repos/"+repository;auto meta=Metadata(api,fetch);const auto branch=Text(meta[@"default_branch"]);
  Need(Text(meta[@"full_name"])==repository && !branch.empty() && branch.size()<=256 && std::all_of(branch.begin(),branch.end(),[](unsigned char c){return c>=33 && c<127;}));
  meta=Metadata(api+"/commits/"+Escape(branch),fetch);const auto commit=Text(meta[@"sha"]);
  Need(Match(commit,"[0-9a-f]{40}") && Text(meta[@"url"])==api+"/commits/"+commit);
  return {repository,"DEVELOPMENT_CODE_SNAPSHOT",commit,commit,"https://codeload.github.com/"+repository+"/zip/"+commit,"",0};
}
}
MacPreview LatestMacPreview(const HelperFetch& fetch) {
  @autoreleasepool {
    const std::string releases = "https://github.com/kanajin/StarryFish/releases";
    id entries = CheckedJson(fetch("https://api.github.com/repos/kanajin/StarryFish/releases?per_page=30",
                                           1024*1024), 1024*1024);
    Need([entries isKindOfClass:[NSArray class]] && [entries count] <= 30);
    MacPreview latest;
    for (id entry in entries) {
      auto item = Object(entry);
      if (!False(item[@"draft"])) continue;
      const auto tag = Text(item[@"tag_name"]);
      constexpr std::string_view prefix = "macos-preview-";
      if (!tag.starts_with(prefix)) continue;
      const auto stamp = tag.substr(prefix.size());
      if (!update::ValidPreviewStamp(stamp)) continue;
      const auto page = releases + "/tag/" + tag;
      Need(Text(item[@"html_url"]) == page);
      id assets = item[@"assets"];
      Need([assets isKindOfClass:[NSArray class]] && [assets count] <= 64);
      const auto zip = "StarryFish-macOS-arm64-preview." + stamp + ".zip";
      MacPreview candidate{stamp, page, {}, 0};
      int packages = 0, checksums = 0;
      for (id value in assets) {
        auto asset = Object(value);
        const auto name = Text(asset[@"name"]);
        if (name != zip && name != "SHA256SUMS.txt") continue;
        Need(Text(asset[@"state"]) == "uploaded" && Integer(asset[@"size"]) > 0 &&
             Text(asset[@"browser_download_url"]) == releases + "/download/" + tag + "/" + name);
        if (name == zip) {
          ++packages;
          candidate.size = static_cast<size_t>(Integer(asset[@"size"]));
          Need(candidate.size <= update::kPackageLimit);
          if (asset[@"digest"] && asset[@"digest"] != [NSNull null]) {
            const auto value = Text(asset[@"digest"]);
            Need(value.starts_with("sha256:") && update::IsSha256(value.substr(7)));
            candidate.digest = value.substr(7);
          }
        } else {
          Need(Integer(asset[@"size"]) <= 4096);
          ++checksums;
        }
      }
      Need(packages == 1 && checksums == 1);
      if (stamp > latest.stamp) latest = candidate;
    }
    Need(!latest.stamp.empty());
    return latest;
  }
}
HelperSource ResolveHelperSource(HelperRole role,const HelperFetch& fetch){
  const auto repository=Repository(role);NSDictionary* meta=nil;
  try{meta=Metadata("https://api.github.com/repos/"+repository+"/releases/latest",fetch);}
  catch(const HelperHttpStatus& error){if(role==HelperRole::Arcarum && error.status==404)return Snapshot(repository,fetch);throw;}
  Need(False(meta[@"draft"]) && False(meta[@"prerelease"]) && Integer(meta[@"id"])>0);
  const auto tag=Text(meta[@"tag_name"]);Need(tag.size()<=64 && Match(tag,"v?[0-9]+(\\.[0-9]+){0,3}") && Text(meta[@"html_url"])=="https://github.com/"+repository+"/releases/tag/"+tag);
  id assets=meta[@"assets"];Need([assets isKindOfClass:[NSArray class]] && [assets count]<=64);
  const auto version=tag.substr(tag[0]=='v'?1:0);std::string escaped;for(char c:version){if(c=='.')escaped+='\\';escaped+=c;}
  const auto pattern=role==HelperRole::Tarou?"Chrome-Extension-Tarou[._-]v?"+escaped+"\\.zip":"(arcarum-dungeon|arcarumDungeon)([._-]v?"+escaped+")?\\.zip";
  NSDictionary* chosen=nil;size_t matches=0;
  for(id asset in assets){auto item=Object(asset);id name=item[@"name"];if([name isKindOfClass:[NSString class]] && [name length]<=255 && Match(Text(name),pattern,true)){chosen=item;++matches;}}
  if(!matches && role==HelperRole::Arcarum){Need([assets count]==0);return Snapshot(repository,fetch);}
  Need(matches==1);const auto name=Text(chosen[@"name"]);const auto size=Integer(chosen[@"size"]);
  const auto url="https://github.com/"+repository+"/releases/download/"+tag+"/"+Escape(name);
  Need(Text(chosen[@"browser_download_url"])==url && Text(chosen[@"state"])=="uploaded" && Integer(chosen[@"id"])>0 && size>=22 && size<=static_cast<int64_t>(kHelperDownloadLimit));
  std::string hash;id digest=chosen[@"digest"];if(digest && digest!=[NSNull null]){hash=Text(digest);Need(Match(hash,"sha256:[0-9a-f]{64}"));hash.erase(0,7);}
  return {repository,"RELEASE_ASSET",tag,"",url,hash,static_cast<size_t>(size)};
}
DownloadedHelpers DownloadLatestHelpers(const HelperFetch& fetch, const std::string& installed_tarou){
  @autoreleasepool {
    DownloadedHelpers result;auto records=[NSMutableArray array];
    const bool update = !installed_tarou.empty();
    for(size_t i=0;i<(update ? 1u : 2u);++i){
      const auto role=i==0?HelperRole::Tarou:HelperRole::Arcarum;const auto source=ResolveHelperSource(role,fetch);
      if (update) {
        const auto installed = browser::ParseExtensionVersion(installed_tarou);
        const auto offered = browser::ParseExtensionVersion(source.tag.substr(source.tag[0]=='v' ? 1 : 0));
        Need(source.kind=="RELEASE_ASSET" && installed && offered);
        if (*offered <= *installed) return result;
      }
      auto& raw=result.archives[i];raw=fetch(source.url,kHelperDownloadLimit);
      Need(raw.size()>=22 && raw.size()<=kHelperDownloadLimit && (!source.size || raw.size()==source.size));
      const auto hash=HelperDigest(raw);Need(source.sha256.empty() || hash==source.sha256);
      const auto package=InspectHelperArchive(raw,role);
      Need(i!=0 || package.archive_prefix=="Chrome-Extension-Tarou/");
      if(source.kind=="RELEASE_ASSET")Need(package.version==source.tag.substr(source.tag[0]=='v'?1:0));
      else Need(package.archive_prefix=="arcarumDungeon-"+source.commit+"/");
      [records addObject:@{@"role":i==0?@"tarou":@"arcarum-dungeon",@"repository":String(source.repository),@"kind":String(source.kind),
          @"tag":String(source.tag),@"commit":source.commit.empty()?(id)[NSNull null]:String(source.commit),@"url":String(source.url),
          @"archive_sha256":String(hash),@"expected_sha256":source.sha256.empty()?(id)[NSNull null]:String(source.sha256),
          @"bytes":@(raw.size()),@"tree_sha256":String(package.tree_sha256),@"version":String(package.version)}];
      if(i)result.description+='\n';result.description+=(i==0?"太郎 ":"肉鸽 ")+package.version+
          (source.kind=="RELEASE_ASSET"?"（正式发布）":"（开发快照 "+source.commit.substr(0,12)+"）");
    }
    auto record=@{@"schema":@1,@"identity":@"PUBLIC_HTTPS_NOT_AUTHOR_SIGNATURE",@"helpers":records};
    auto data=[NSJSONSerialization dataWithJSONObject:record options:NSJSONWritingSortedKeys error:nil];Need(data && data.length<=16384);
    result.source_record.assign(static_cast<const char*>(data.bytes),data.length);return result;
  }
}
}
