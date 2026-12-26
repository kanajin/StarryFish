#import <Foundation/Foundation.h>
#include "helper_download.h"
#include "update_asset.h"
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include "component_package.h"
#include <algorithm>
#include <chrono>
#include <stdexcept>

namespace starryfish::mac {
namespace {
bool SourceURL(const std::string& text,bool metadata){
  if(text.empty() || text.size()>8192 || !std::all_of(text.begin(),text.end(),[](unsigned char c){return c>=33 && c<127 && c!='\\';}))return false;
  auto value=[NSURLComponents componentsWithString:[NSString stringWithUTF8String:text.c_str()]];
  const auto host=value.host.lowercaseString;
  return value.URL && host.length && [value.scheme.lowercaseString isEqualToString:@"https"] &&
      !value.user && !value.password && !value.fragment && (!value.port || value.port.integerValue==443) &&
      (metadata?[host isEqualToString:@"api.github.com"]:[@[@"github.com",@"codeload.github.com",@"release-assets.githubusercontent.com",@"objects.githubusercontent.com"] containsObject:host]);
}
}
bool HelperDownloadURL(const std::string& text){return SourceURL(text,false);}
bool HelperMetadataURL(const std::string& text){return SourceURL(text,true);}
bool HelperDownloadRedirect(const std::string& from,const std::string& to){return HelperMetadataURL(from)?HelperMetadataURL(to):HelperDownloadURL(from) && HelperDownloadURL(to);}
bool HelperDownloadResponse(int status,int64_t length,const std::string& encoding,size_t limit){
  auto lower=encoding;std::transform(lower.begin(),lower.end(),lower.begin(),[](unsigned char c){return c>='A' && c<='Z'?c+32:c;});
  return limit && limit<=kHelperDownloadLimit && status==200 && length>=-1 && length<=static_cast<int64_t>(limit) && (lower.empty() || lower=="identity");
}
bool HelperDownloadChunk(size_t received,size_t count,size_t limit){return limit && limit<=kHelperDownloadLimit && received<=limit && count<=limit-received;}
}

@interface StarryFishHelperTransfer : NSObject <NSURLSessionDataDelegate> {
 @public
  std::string bytes;
  bool success;
  int status;
  int output;
  size_t received;
 @private
  NSCondition* condition_;
  bool finished_,accepted_,failed_;
  int64_t expected_;
  unsigned redirects_;
  size_t limit_;
  bool metadata_;
}
- (instancetype)initWithLimit:(size_t)limit metadata:(bool)metadata;
- (bool)waitUntil:(NSDate*)deadline;
@end
@implementation StarryFishHelperTransfer
- (instancetype)initWithLimit:(size_t)limit metadata:(bool)metadata {if((self=[super init])){condition_=[[NSCondition alloc] init];expected_=-1;output=-1;limit_=limit;metadata_=metadata;}return self;}
- (void)dealloc {if(output>=0)close(output);[condition_ release];[super dealloc];}
- (bool)waitUntil:(NSDate*)deadline {
  [condition_ lock];while(!finished_ && [condition_ waitUntilDate:deadline]){}
  const bool ready=finished_;[condition_ unlock];return ready;
}
- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task willPerformHTTPRedirection:(NSHTTPURLResponse*)response newRequest:(NSURLRequest*)request completionHandler:(void (^)(NSURLRequest*))completion {
  if(++redirects_>4 || !response.URL.absoluteString || !request.URL.absoluteString || !starryfish::mac::HelperDownloadRedirect(response.URL.absoluteString.UTF8String,request.URL.absoluteString.UTF8String) || ![request.HTTPMethod isEqualToString:@"GET"]){failed_=true;completion(nil);return;}
  // Start each hop without inherited authorization, cookies or response headers.
  auto next=[NSMutableURLRequest requestWithURL:request.URL cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:60];
  [next setValue:@"identity" forHTTPHeaderField:@"Accept-Encoding"];
  [next setValue:metadata_?@"application/vnd.github+json":@"application/octet-stream" forHTTPHeaderField:@"Accept"];
  [next setValue:@"StarryFish-FirstInstall" forHTTPHeaderField:@"User-Agent"];completion(next);
}
- (void)URLSession:(NSURLSession*)session didReceiveChallenge:(NSURLAuthenticationChallenge*)challenge completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition,NSURLCredential*))completion {
  completion([challenge.protectionSpace.authenticationMethod isEqualToString:NSURLAuthenticationMethodServerTrust]?NSURLSessionAuthChallengePerformDefaultHandling:NSURLSessionAuthChallengeCancelAuthenticationChallenge,nil);
}
- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task didReceiveChallenge:(NSURLAuthenticationChallenge*)challenge completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition,NSURLCredential*))completion {
  [self URLSession:session didReceiveChallenge:challenge completionHandler:completion];
}
- (void)URLSession:(NSURLSession*)session dataTask:(NSURLSessionDataTask*)task didReceiveResponse:(NSURLResponse*)response completionHandler:(void (^)(NSURLSessionResponseDisposition))completion {
  auto http=[response isKindOfClass:[NSHTTPURLResponse class]]?(NSHTTPURLResponse*)response:nil;
  auto encoding=[http valueForHTTPHeaderField:@"Content-Encoding"];
  const bool source=!failed_ && http && http.URL.absoluteString &&
      (metadata_?starryfish::mac::HelperMetadataURL(http.URL.absoluteString.UTF8String):starryfish::mac::HelperDownloadURL(http.URL.absoluteString.UTF8String));
  if(source)status=static_cast<int>(http.statusCode);
  const auto length = http.expectedContentLength;
  accepted_ = source && (output >= 0
    ? status == 200 && (length == -1 || length == static_cast<int64_t>(limit_)) &&
      (!encoding.length || [encoding.lowercaseString isEqualToString:@"identity"])
    : starryfish::mac::HelperDownloadResponse(status,length,encoding?encoding.UTF8String:"",limit_));
  expected_=http.expectedContentLength;if(!accepted_)failed_=true;
  completion(accepted_?NSURLSessionResponseAllow:NSURLSessionResponseCancel);
}
- (void)URLSession:(NSURLSession*)session dataTask:(NSURLSessionDataTask*)task didReceiveData:(NSData*)data {
  if (!accepted_ || failed_ || received > limit_ || data.length > limit_-received) {
    failed_=true; [task cancel]; return;
  }
  if (output >= 0) {
    const auto* bytes = static_cast<const char*>(data.bytes);
    for (size_t offset=0; offset<data.length;) {
      const auto size = write(output, bytes+offset, data.length-offset);
      if (size < 0 && errno == EINTR) continue;
      if (size <= 0) { failed_=true; [task cancel]; return; }
      offset += size;
    }
  } else {
    try { bytes.append(static_cast<const char*>(data.bytes),data.length); }
    catch (...) { failed_=true; [task cancel]; return; }
  }
  received += data.length;
}
- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task didCompleteWithError:(NSError*)error {
  [condition_ lock];success=!error && accepted_ && !failed_ && (expected_<0 || received==static_cast<uint64_t>(expected_)) && (output<0 || received==limit_);
  finished_=true;[condition_ signal];[condition_ unlock];
}
@end

namespace starryfish::mac {
namespace {
std::string Fetch(const std::string& address,size_t limit,double timeout=90,int destination=-1){
  const bool metadata=HelperMetadataURL(address);
  if((!metadata && !HelperDownloadURL(address)) || !limit || limit>(destination>=0 ? update::kPackageLimit : kHelperDownloadLimit) || timeout<=0)throw std::runtime_error("Helper download source rejected");
  auto config=[NSURLSessionConfiguration ephemeralSessionConfiguration];
  config.URLCache=nil;config.HTTPCookieStorage=nil;config.URLCredentialStorage=nil;config.HTTPShouldSetCookies=NO;
  config.requestCachePolicy=NSURLRequestReloadIgnoringLocalCacheData;config.timeoutIntervalForRequest=std::min(60.0,timeout);config.timeoutIntervalForResource=timeout;
  config.HTTPAdditionalHeaders=@{@"Accept-Encoding":@"identity",@"Accept":metadata?@"application/vnd.github+json":@"application/octet-stream",@"User-Agent":@"StarryFish-FirstInstall"};
  auto transfer=[[StarryFishHelperTransfer alloc] initWithLimit:limit metadata:metadata];auto queue=[[[NSOperationQueue alloc] init] autorelease];queue.maxConcurrentOperationCount=1;
  if (destination >= 0) {
    transfer->output = fcntl(destination, F_DUPFD_CLOEXEC, 0);
    if (transfer->output < 0) { [transfer release]; throw std::runtime_error("Update file unavailable"); }
  }
  auto session=[[NSURLSession sessionWithConfiguration:config delegate:transfer delegateQueue:queue] retain];
  auto task=[session dataTaskWithURL:[NSURL URLWithString:[NSString stringWithUTF8String:address.c_str()]]];[task resume];
  const bool finished=[transfer waitUntil:[NSDate dateWithTimeIntervalSinceNow:timeout]];
  const bool valid=finished && transfer->success;const int status=finished?transfer->status:0;
  std::string result;if(valid)result=std::move(transfer->bytes);
  [session invalidateAndCancel];[session release];[transfer release];
  if(!valid){if(status && status!=200)throw HelperHttpStatus(status);throw std::runtime_error("Helper network, TLS or response verification failed");}
  return result;
}
}
void DownloadPreview(const MacPreview& preview, int fd) {
  if (!update::NewerPreview("20000101", preview.stamp) || !update::IsSha256(preview.digest) ||
      !preview.size || preview.size > update::kPackageLimit || fd < 0)
    throw std::runtime_error("Invalid preview");
  const auto base = "https://github.com/kanajin/StarryFish/releases/download/macos-preview-" + preview.stamp + "/";
  const auto name = "StarryFish-macOS-arm64-preview." + preview.stamp + ".zip";
  if (!update::MatchesChecksum(Fetch(base+"SHA256SUMS.txt",4096,30), name, preview.digest))
    throw std::runtime_error("Unverified preview checksum");
  Fetch(base+name,preview.size,600,fd);
}
MacPreview LatestMacPreview() {
  @autoreleasepool {
    return LatestMacPreview([](const std::string& url, size_t limit) { return Fetch(url, limit, 20); });
  }
}
DownloadedHelpers DownloadLatestHelpers(const std::string& installed_tarou){
  @autoreleasepool {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(240);
    return DownloadLatestHelpers([deadline](const std::string& url,size_t limit){
      const auto remaining=std::chrono::duration<double>(deadline-std::chrono::steady_clock::now()).count();
      return Fetch(url,limit,std::min(90.0,remaining));
    },installed_tarou);
  }
}
}
