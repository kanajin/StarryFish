#include "cache_disk.h"
#include "cache_record_model.h"
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/sha.h>
#include <cstdio>
#endif
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
namespace starryfish::posix::cache {
namespace {
using namespace gbrowser::cache;
timespec Modified(const struct stat& st) {
#ifdef __APPLE__
  return st.st_mtimespec;
#else
  return st.st_mtim;
#endif
}
timespec Changed(const struct stat& st) {
#ifdef __APPLE__
  return st.st_ctimespec;
#else
  return st.st_ctim;
#endif
}
void Require(bool value) {if(!value) throw StorageFailure();}
struct File {
  int value;
  explicit File(int fd):value(fd) {}
  ~File() {if(value>=0) close(value);}
  File(const File&)=delete;
};
bool Name(const std::string& name,const char* suffix) {
  return name.size()==68 && name.compare(64,4,suffix)==0 && name.substr(0,64).find_first_not_of("0123456789abcdef")==name.npos;
}
struct stat Checked(const PrivateDirectory& root,const std::string& name,int fd) {
  struct stat held{},named{};root.Verify();
  Require(fd>=0 && !fstat(fd,&held) && S_ISREG(held.st_mode) && held.st_uid==getuid() && held.st_nlink==1 && !(held.st_mode&077) &&
      !fstatat(root.fd(),name.c_str(),&named,AT_SYMLINK_NOFOLLOW) && named.st_dev==held.st_dev && named.st_ino==held.st_ino);
  return held;
}
int Open(const PrivateDirectory& root,const std::string& name,int flags) {
  root.Verify();return openat(root.fd(),name.c_str(),flags|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK,0600);
}
bool Idle(uint64_t used,uint64_t now) {return now<used || now-used>kIdleLimit;}
void Stamp(int fd,uint64_t now) {
  Require(now<=32503680000ULL);
  const struct timespec times[2]={{0,UTIME_OMIT},{static_cast<time_t>(now),0}};
  Require(!futimens(fd,times));
}
void Delete(const PrivateDirectory& root,const std::string& name,int fd) {
  Checked(root,name,fd);Require(!unlinkat(root.fd(),name.c_str(),0));Require(!fsync(root.fd()));root.Verify();
}
void Delete(const PrivateDirectory& root,const std::string& name) {
  File file(Open(root,name,O_RDONLY));if(file.value<0 && errno==ENOENT) return;
  Delete(root,name,file.value);
}
}
uint64_t Now() {
  const auto value=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  return value<0?0:static_cast<uint64_t>(value);
}
std::string Digest(const std::string& bytes) {
  Require(bytes.size()<=gbrowser::cache::kBodyLimit+32768);
#ifdef __APPLE__
  std::array<unsigned char,CC_SHA256_DIGEST_LENGTH> hash{};CC_SHA256(bytes.data(),static_cast<CC_LONG>(bytes.size()),hash.data());
#else
  std::array<unsigned char, SHA256_DIGEST_LENGTH> hash{};
  Require(SHA256(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), hash.data()) != nullptr);
#endif
  const char* hex="0123456789abcdef";std::string result;
  for(auto value:hash) {result+=hex[value>>4];result+=hex[value&15];}return result;
}
DiskCache::DiskCache(std::shared_ptr<PrivateDirectory> root,uint64_t limit,uint64_t now):root_(std::move(root)),limit_(limit) {
  Require(root_ && limit_<=kDiskLimit);root_->Verify();
#ifdef __APPLE__
  constexpr char marker[]="StarryFish macOS public static cache v1\n";
#else
  constexpr char marker[]="StarryFish Linux public static cache v1\n";
#endif
  if(!root_->Read("owner")) {Require(root_->Empty());root_->CreateFile("owner",marker);}
  Require(root_->Read("owner")==marker);
  lock_=Open(*root_,"cache.lock",O_RDWR|O_CREAT);
  try {
    Checked(*root_,"cache.lock",lock_);Require(!flock(lock_,LOCK_EX|LOCK_NB));
    for(const auto& name:root_->Entries()) {
      if(Name(name,".tmp")) {Delete(*root_,name);continue;}
      if(!Name(name,".sfc")) continue;
      File file(Open(*root_,name,O_RDONLY));const auto st=Checked(*root_,name,file.value);
      Require(st.st_size>=0 && static_cast<uint64_t>(st.st_size)<=kBodyLimit+32768 && Modified(st).tv_sec>=0);
      const auto size=static_cast<uint64_t>(st.st_size);
      items_[name.substr(0,64)]={size,static_cast<uint64_t>(Modified(st).tv_sec),++generation_,static_cast<uint64_t>(st.st_dev),st.st_ino};stats_.bytes+=size;
    }
    stats_.files=items_.size();PurgeIdle(now);Trim(0);stats_.available=true;
  } catch(...) {if(lock_>=0) close(lock_);lock_=-1;throw;}
}
DiskCache::~DiskCache() {if(lock_>=0) close(lock_);}
void DiskCache::Verify() const {Checked(*root_,"cache.lock",lock_);}
void DiskCache::Remove(const std::string& key) {
  Verify();const auto found=items_.find(key);if(found==items_.end()) return;
  const auto name=key+".sfc";File file(Open(*root_,name,O_RDONLY));
  if(file.value>=0 || errno!=ENOENT) {
    const auto st=Checked(*root_,name,file.value);
    Require(static_cast<uint64_t>(st.st_dev)==found->second.device && st.st_ino==found->second.inode);
    Delete(*root_,name,file.value);
  }
  stats_.bytes-=found->second.size;items_.erase(found);stats_.files=items_.size();
}
void DiskCache::PurgeIdle(uint64_t now) {
  Verify();
  for(auto it=items_.begin();it!=items_.end();) {
    const auto current=it++;
    if(Idle(current->second.used,now)) {try {Remove(current->first);} catch(...) {++stats_.errors;}}
  }
}
void DiskCache::Trim(uint64_t incoming) {
  while(!items_.empty() && (stats_.bytes+incoming>limit_ || items_.size()>=120000)) {
    const auto oldest=std::min_element(items_.begin(),items_.end(),[](const auto& left,const auto& right){return left.second.used<right.second.used;});
    Remove(oldest->first);
  }
}
std::optional<Entry> DiskCache::Lookup(const std::string& url,uint64_t now) {
  try {
    Verify();if(!StaticUrl(url)) {++stats_.misses;return {};}
    const auto key=Digest(url);const auto found=items_.find(key);
    if(found!=items_.end()) {
      const auto name=key+".sfc";File file(Open(*root_,name,O_RDONLY));
      if(file.value>=0) {
        const auto before=Checked(*root_,name,file.value);
        Require(static_cast<uint64_t>(before.st_dev)==found->second.device && before.st_ino==found->second.inode &&
            before.st_size>=0 && static_cast<uint64_t>(before.st_size)==found->second.size);
        std::string bytes;std::array<char,16384> buffer{};
        for(;;) {
          const auto count=read(file.value,buffer.data(),buffer.size());if(count<0 && errno==EINTR) continue;
          Require(count>=0);if(!count) break;Require(bytes.size()+count<=kBodyLimit+32768);bytes.append(buffer.data(),count);
        }
        const auto after=Checked(*root_,name,file.value);
        Require(bytes.size()==found->second.size && after.st_size==before.st_size && Modified(after).tv_sec==Modified(before).tv_sec &&
            Modified(after).tv_nsec==Modified(before).tv_nsec && Changed(after).tv_sec==Changed(before).tv_sec && Changed(after).tv_nsec==Changed(before).tv_nsec);
        auto entry=gbrowser::cache::DecodeRecord(bytes,Digest);
        if(entry.url==url && !Idle(found->second.used,now) && !ReplayHeaders(entry,now).empty()) {Verify();entry.generation=found->second.generation;return entry;}
      } else Require(errno==ENOENT);
      Remove(key);
    }
  } catch(...) {++stats_.errors;}
  ++stats_.misses;return {};
}
void DiskCache::Hit(const std::string& url,uint64_t generation,uint64_t now) {
  Verify();if(!StaticUrl(url)) return;
  const auto key=Digest(url);const auto found=items_.find(key);
  if(found==items_.end() || found->second.generation!=generation || now<found->second.used) return;
  const auto name=key+".sfc";File file(Open(*root_,name,O_RDWR));const auto st=Checked(*root_,name,file.value);
  Require(static_cast<uint64_t>(st.st_dev)==found->second.device && st.st_ino==found->second.inode);
  Stamp(file.value,now);Require(!fsync(file.value));Checked(*root_,name,file.value);Verify();found->second.used=now;
}
void DiskCache::Store(const Entry& entry,uint64_t now) {
  Verify();
  if(entry.body.empty() || entry.body.size()>kBodyLimit || entry.headers.size()>16384 || !StaticUrl(entry.url) ||
      entry.expires<=entry.stored || entry.expires-entry.stored>kIdleLimit || ReplayHeaders(entry,now).empty()) return;
  const auto bytes=gbrowser::cache::EncodeRecord(entry,Digest);if(bytes.size()>limit_) return;
  const auto key=Digest(entry.url),pending=key+".tmp",destination=key+".sfc";
  Remove(key);Trim(bytes.size());
  File file(Open(*root_,pending,O_RDWR|O_CREAT|O_EXCL));Checked(*root_,pending,file.value);
  bool published=false;
  try {
    size_t offset=0;
    while(offset<bytes.size()) {const auto count=write(file.value,bytes.data()+offset,bytes.size()-offset);if(count<0 && errno==EINTR) continue;Require(count>0);offset+=count;}
    Stamp(file.value,now);Require(!fsync(file.value));const auto st=Checked(*root_,pending,file.value);
#ifdef __APPLE__
    Require(!renameatx_np(root_->fd(),pending.c_str(),root_->fd(),destination.c_str(),RENAME_EXCL));
#else
    Require(!renameat2(root_->fd(),pending.c_str(),root_->fd(),destination.c_str(),RENAME_NOREPLACE));
#endif
    published=true;
    Checked(*root_,destination,file.value);Require(!fsync(root_->fd()));Verify();
    items_[key]={bytes.size(),now,++generation_,static_cast<uint64_t>(st.st_dev),st.st_ino};stats_.bytes+=bytes.size();stats_.files=items_.size();++stats_.writes;
  } catch(...) {
    if(!published) {try {Delete(*root_,pending,file.value);} catch(...) {}}
    throw;
  }
}
void DiskCache::Clear() {
  Verify();while(!items_.empty()) Remove(items_.begin()->first);
  for(const auto& name:root_->Entries()) if(Name(name,".sfc") || Name(name,".tmp")) Delete(*root_,name);
}
}
