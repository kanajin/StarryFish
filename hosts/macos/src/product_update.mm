#import <Foundation/Foundation.h>
#import <Security/Security.h>
#include "product_update.h"
#include "local_store.h"
#include "update_asset.h"
#include <CommonCrypto/CommonDigest.h>
#include <array>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <mach/machine.h>
#include <sys/stat.h>
#include <unistd.h>

namespace starryfish::mac {
namespace fs = std::filesystem;
namespace {
constexpr char kName[] = "StarryFish.app";
void Require(bool value) { if (!value) throw StorageFailure(); }
struct File {
  int fd;
  explicit File(int descriptor) : fd(descriptor) { Require(fd >= 0); }
  ~File() { close(fd); }
  File(const File&) = delete;
};
constexpr int kDirectory = O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC;
bool Same(int parent, const char* name, int expected) {
  struct stat a{}, b{};
  return !fstat(expected,&a) && !fstatat(parent,name,&b,AT_SYMLINK_NOFOLLOW) &&
         S_ISDIR(a.st_mode) && S_ISDIR(b.st_mode) && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}
NSString* Path(const fs::path& path) {
  auto string = [NSFileManager.defaultManager stringWithFileSystemRepresentation:path.c_str()
                                                                        length:path.native().size()];
  Require(string != nil);
  return string;
}
bool Run(NSString* tool, NSArray* arguments) {
  auto task = [[[NSTask alloc] init] autorelease];
  task.executableURL = [NSURL fileURLWithPath:tool];
  task.arguments = arguments;
  task.standardOutput = NSFileHandle.fileHandleWithNullDevice;
  task.standardError = NSFileHandle.fileHandleWithNullDevice;
  if (![task launchAndReturnError:nil]) return false;
  [task waitUntilExit];
  return task.terminationReason == NSTaskTerminationReasonExit && task.terminationStatus == 0;
}
std::string Digest(int fd, size_t expected) {
  struct stat info{};
  Require(!fsync(fd) && !fstat(fd,&info) && S_ISREG(info.st_mode) && info.st_nlink==1 &&
          info.st_size == static_cast<off_t>(expected) && lseek(fd,0,SEEK_SET)==0);
  CC_SHA256_CTX context;
  Require(CC_SHA256_Init(&context)==1);
  std::array<uint8_t,65536> buffer{};
  size_t total = 0;
  for (;;) {
    const auto n = read(fd,buffer.data(),buffer.size());
    if (n<0 && errno==EINTR) continue;
    Require(n>=0);
    if (!n) break;
    total += static_cast<size_t>(n);
    Require(total<=expected && CC_SHA256_Update(&context,buffer.data(),static_cast<CC_LONG>(n))==1);
  }
  unsigned char hash[CC_SHA256_DIGEST_LENGTH];
  Require(total==expected && CC_SHA256_Final(hash,&context)==1);
  std::string result;
  for (auto byte : hash) {
    result += "0123456789abcdef"[byte>>4];
    result += "0123456789abcdef"[byte&15];
  }
  return result;
}
std::string VerifyBundle(const fs::path& app, const std::string& stamp) {
  Require(app == fs::canonical(app) && app.filename() == kName);
  auto plist = [NSDictionary dictionaryWithContentsOfFile:Path(app/"Contents/Info.plist")];
  Require([@"org.starryfish.browser" isEqual:plist[@"CFBundleIdentifier"]] &&
          [@"StarryFish" isEqual:plist[@"CFBundleExecutable"]] &&
          [[NSString stringWithUTF8String:stamp.c_str()] isEqual:plist[@"StarryFishPreviewDate"]]);
  const auto exe = app/"Contents/MacOS/StarryFish";
  Require(fs::canonical(exe)==exe && fs::is_regular_file(exe));
  auto binary = [NSURL fileURLWithPath:Path(exe)];
  auto architectures = CFBundleCopyExecutableArchitecturesForURL((CFURLRef)binary);
  Require(architectures != nullptr);
  const bool native = [(NSArray*)architectures containsObject:@(CPU_TYPE_ARM64)];
  CFRelease(architectures);
  Require(native && Run(@"/usr/bin/codesign", @[@"--verify",@"--deep",@"--strict",Path(app)]));
  SecStaticCodeRef code = nullptr;
  auto url = [NSURL fileURLWithPath:Path(app) isDirectory:YES];
  Require(SecStaticCodeCreateWithPath((CFURLRef)url,kSecCSDefaultFlags,&code)==errSecSuccess);
  CFDictionaryRef info = nullptr;
  const auto status = SecCodeCopySigningInformation(code,kSecCSSigningInformation,&info);
  CFRelease(code);
  Require(status==errSecSuccess && info);
  NSString* team = [(NSDictionary*)info objectForKey:(NSString*)kSecCodeInfoTeamIdentifier];
  const std::string result = team ? team.UTF8String : "";
  CFRelease(info);
  return result;
}
fs::path InstalledPath() {
  auto url = NSBundle.mainBundle.bundleURL;
  Require(url.isFileURL && url.fileSystemRepresentation);
  const fs::path app(url.fileSystemRepresentation);
  Require(app.is_absolute() && fs::canonical(app)==app && app.filename()==kName &&
          app.string().find("/AppTranslocation/")==std::string::npos);
  struct stat info{};
  Require(!lstat(app.c_str(),&info) && S_ISDIR(info.st_mode) && info.st_uid==geteuid() &&
          !(info.st_mode & S_IWOTH) && !access(app.parent_path().c_str(), W_OK|X_OK));
  return app;
}
}

bool SwapDirectories(int installed_parent, int staged_parent, int installed, int staged) {
  return Same(installed_parent,kName,installed) && Same(staged_parent,kName,staged) &&
         !renameatx_np(installed_parent,kName,staged_parent,kName,RENAME_SWAP);
}
std::string InstalledPreview() {
  NSString* stamp = [NSBundle.mainBundle objectForInfoDictionaryKey:@"StarryFishPreviewDate"];
  return [stamp isKindOfClass:[NSString class]] && stamp.UTF8String ? stamp.UTF8String : "";
}
bool CanUpdate(const MacPreview& preview) {
  if (!update::NewerPreview(InstalledPreview(),preview.stamp) || !update::IsSha256(preview.digest) ||
      !preview.size || preview.size > update::kPackageLimit) return false;
  try { InstalledPath(); return true; } catch (...) { return false; }
}

class PreparedUpdate {
 public:
  fs::path app, work;
  File parent, original;
  std::shared_ptr<PrivateDirectory> stage;
  std::unique_ptr<File> candidate;
  std::string installed, target;
  bool exchanged = false;
  PreparedUpdate() : app(InstalledPath()), parent(open(app.parent_path().c_str(),kDirectory)),
      original(openat(parent.fd,kName,kDirectory)), installed(InstalledPreview()) {}
  ~PreparedUpdate() {
    // This fresh directory is ours only until the exchange. Never remove a
    // previous installation, including when the relaunch result is uncertain.
    if (!stage || exchanged) return;
    try {
      stage->Verify();
      [NSFileManager.defaultManager removeItemAtPath:Path(work) error:nil];
    } catch (...) {}
  }
  void Verify() const {
    stage->Verify();
    Require(Same(parent.fd,work.filename().c_str(),stage->fd()) &&
            Same(parent.fd,kName,original.fd) && Same(stage->fd(),kName,candidate->fd));
    const auto team = VerifyBundle(app,installed);
    const auto next = VerifyBundle(work/kName,target);
    Require(team.empty() || next==team);
  }
};
std::shared_ptr<PreparedUpdate> PrepareUpdate(const MacPreview& preview) {
  @autoreleasepool {
    Require(CanUpdate(preview));
    auto ready = std::make_shared<PreparedUpdate>();
    ready->target = preview.stamp;
    auto dir = (ready->app.parent_path() / "StarryFish Backup XXXXXX").string();
    Require(mkdtemp(dir.data()) != nullptr);
    ready->work = dir;
    ready->stage = std::make_shared<PrivateDirectory>(dir);
    auto& stage = *ready->stage;
    const auto archive = ready->work / "preview.zip";
    File file(openat(stage.fd(),"preview.zip",O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
    DownloadPreview(preview,file.fd);
    Require(Digest(file.fd,preview.size)==preview.digest);
    stage.Verify();
    // Only the fixed release workflow's verified ZIP is passed to ditto.
    Require(Run(@"/usr/bin/ditto",@[@"-x",@"-k",Path(archive),Path(ready->work)]));
    Require(!unlinkat(stage.fd(),"preview.zip",0));
    Require(stage.Entries(2)==std::vector<std::string>{kName});
    ready->candidate = std::make_unique<File>(openat(stage.fd(),kName,kDirectory));
    ready->Verify();
    return ready;
  }
}
bool InstallAndReopen(const std::shared_ptr<PreparedUpdate>& ready) {
  try {
    Require(ready && update::NewerPreview(ready->installed,ready->target) &&
            ready->app==InstalledPath() && ready->installed==InstalledPreview());
    ready->Verify();
    if (!SwapDirectories(ready->parent.fd,ready->stage->fd(),ready->original.fd,ready->candidate->fd)) return false;
    ready->exchanged = true;
    if (Same(ready->parent.fd,kName,ready->candidate->fd) &&
        Run(@"/usr/bin/open",@[@"-n",Path(ready->app)])) return true;
    SwapDirectories(ready->parent.fd,ready->stage->fd(),ready->candidate->fd,ready->original.fd);
  } catch (...) {}
  return false;
}
}  // namespace starryfish::mac
