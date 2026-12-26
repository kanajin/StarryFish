#include "closed_indexeddb_image.h"
#include "closed_leveldb.h"
#include "closed_source_locks.h"
#include "backup_crypto.h"
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <map>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace starryfish::mac {
namespace {
namespace fs=std::filesystem;
constexpr size_t kBudget=64*1024*1024,kEntries=512;
void Need(bool value) { if (!value) throw StorageFailure(); }
void Leaf(const std::string& value) {
  Need(!value.empty() && value.size()<=256 && value!="." && value!=".." &&
      value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")==value.npos);
}
struct File { int fd; explicit File(int value):fd(value) { Need(fd>=0); } ~File() { close(fd); } };
struct Buffer { gbrowser::BackupBytes bytes; ~Buffer() { if (!bytes.empty()) gbrowser::backup_crypto::Erase(bytes.data(),bytes.size()); } };
void Same(const struct stat& a,const struct stat& b) {
  Need(a.st_dev==b.st_dev && a.st_ino==b.st_ino && a.st_uid==b.st_uid && a.st_mode==b.st_mode && a.st_nlink==b.st_nlink && a.st_size==b.st_size &&
      a.st_mtimespec.tv_sec==b.st_mtimespec.tv_sec && a.st_mtimespec.tv_nsec==b.st_mtimespec.tv_nsec &&
      a.st_ctimespec.tv_sec==b.st_ctimespec.tv_sec && a.st_ctimespec.tv_nsec==b.st_ctimespec.tv_nsec);
}
struct stat Named(const PrivateDirectory& directory,const std::string& leaf) {
  directory.Verify(); struct stat value{}; Need(!fstatat(directory.fd(),leaf.c_str(),&value,AT_SYMLINK_NOFOLLOW)); return value;
}
struct stat Directory(const PrivateDirectory& directory) {
  directory.Verify(); struct stat value{}; Need(!fstat(directory.fd(),&value)); return value;
}
std::vector<std::string> Names(const PrivateDirectory& directory) {
  auto names=directory.Entries(kEntries+1); std::sort(names.begin(),names.end()); return names;
}
gbrowser::SensitiveBytes ReadFile(const PrivateDirectory& parent,const std::string& name,const struct stat& expected) {
  Need(S_ISREG(expected.st_mode) && expected.st_uid==getuid() && !(expected.st_mode&077) && expected.st_nlink==1 && expected.st_size>=0 && expected.st_size<=kBudget);
  auto& registry=closed_source::All(); std::lock_guard guard(registry.mutex);
  const auto named=Named(parent,name); Same(expected,named); Need(!registry.held.count({named.st_dev,named.st_ino}));
  File input(openat(parent.fd(),name.c_str(),O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC)); struct stat opened{};
  Need(!fstat(input.fd,&opened)); Same(expected,opened); Buffer output{gbrowser::BackupBytes(expected.st_size)};
  size_t at=0;
  while (at<output.bytes.size()) { const auto size=read(input.fd,output.bytes.data()+at,output.bytes.size()-at); if (size<0 && errno==EINTR) continue; Need(size>0); at+=size; }
  Need(!fstat(input.fd,&opened)); Same(expected,opened); Same(expected,Named(parent,name));
  return gbrowser::SensitiveBytes(std::move(output.bytes));
}
bool Contains(const fs::path& a,const fs::path& b) { return std::mismatch(a.begin(),a.end(),b.begin(),b.end()).first==a.end(); }
struct stat WriteFile(const PrivateDirectory& parent,const std::string& name,const gbrowser::SensitiveBytes& contents) {
  auto& registry=closed_source::All(); std::lock_guard guard(registry.mutex); parent.Verify();
  File output(openat(parent.fd(),name.c_str(),O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600)); struct stat initial{},after{};
  Need(!fstat(output.fd,&initial) && S_ISREG(initial.st_mode) && initial.st_uid==getuid() && !(initial.st_mode&077) && initial.st_nlink==1 && initial.st_size==0);
  const auto& bytes=contents.bytes(); size_t at=0;
  while (at<bytes.size()) { const auto size=write(output.fd,bytes.data()+at,bytes.size()-at); if (size<0 && errno==EINTR) continue; Need(size>0); at+=size; }
  Need(!fsync(output.fd) && !fstat(output.fd,&after) && after.st_dev==initial.st_dev && after.st_ino==initial.st_ino && after.st_mode==initial.st_mode &&
      after.st_uid==initial.st_uid && after.st_nlink==1 && after.st_size==static_cast<off_t>(bytes.size()) && !fsync(parent.fd()));
  Same(after,Named(parent,name)); return after;
}
}
struct ClosedIndexedDbImage::Platform {
  std::shared_ptr<PrivateDirectory> parent;
  std::unique_ptr<ClosedLevelDb> database;
  ClosedLevelDbImage image;
  struct BlobDir { fs::path relative; std::shared_ptr<PrivateDirectory> directory; struct stat identity; std::vector<std::string> names; };
  struct BlobFile { fs::path relative; std::shared_ptr<PrivateDirectory> parent; std::string name; struct stat identity; gbrowser::SensitiveBytes data; };
  std::vector<BlobDir> directories;
  std::vector<BlobFile> files;
  std::string database_leaf,blob_leaf;
  struct stat parent_identity{};
  const pid_t owner=getpid();
  mutable bool failed=false;
  size_t bytes=0,entries=0;
  Platform(const PrivateDirectory& input,const std::string& leaf):database_leaf(leaf) {
    Leaf(leaf); constexpr std::string_view suffix=".indexeddb.leveldb";
    Need(leaf.ends_with(suffix) && leaf.size()>suffix.size()); blob_leaf=leaf.substr(0,leaf.size()-suffix.size())+".indexeddb.blob";
    parent=std::make_shared<PrivateDirectory>(input.path()); parent_identity=Directory(*parent);
    database=std::make_unique<ClosedLevelDb>(parent->path()/leaf); image=database->ReadFileImage(); bytes=image.source_bytes; entries=image.source_entries;
    struct stat blob{};
    if (!fstatat(parent->fd(),blob_leaf.c_str(),&blob,AT_SYMLINK_NOFOLLOW)) {
      Need(S_ISDIR(blob.st_mode)); Capture({},std::make_shared<PrivateDirectory>(parent->path()/blob_leaf),0);
    } else Need(errno==ENOENT);
    Verify();
  }
  void Capture(const fs::path& relative,std::shared_ptr<PrivateDirectory> directory,size_t depth) {
    Need(depth<=4 && ++entries<=kEntries); const auto before=Directory(*directory); const auto names=Names(*directory);
    directories.push_back({relative,directory,before,names});
    for (const auto& name:names) {
      Need(!name.empty() && name.size()<=20 && name.find_first_not_of("0123456789abcdefABCDEF")==name.npos);
      const auto entry=Named(*directory,name);
      if (S_ISDIR(entry.st_mode)) Capture(relative/name,std::make_shared<PrivateDirectory>(directory->path()/name),depth+1);
      else {
        Need(S_ISREG(entry.st_mode) && entry.st_size>=0 && static_cast<uint64_t>(entry.st_size)<=kBudget-bytes && ++entries<=kEntries);
        bytes+=entry.st_size; auto data=ReadFile(*directory,name,entry); files.push_back({relative/name,directory,name,entry,std::move(data)});
      }
    }
    Same(before,Directory(*directory)); Need(Names(*directory)==names);
  }
  void Verify() const {
    Need(!failed && owner==getpid()); Same(parent_identity,Directory(*parent)); database->Verify();
    if (directories.empty()) { struct stat value{}; Need(fstatat(parent->fd(),blob_leaf.c_str(),&value,AT_SYMLINK_NOFOLLOW) && errno==ENOENT); }
    for (const auto& directory:directories) { Same(directory.identity,Directory(*directory.directory)); Need(Names(*directory.directory)==directory.names); }
    for (const auto& file:files) Same(file.identity,Named(*file.parent,file.name));
  }
};
ClosedIndexedDbImage::ClosedIndexedDbImage(const PrivateDirectory& parent,const std::string& leaf):platform_(std::make_unique<Platform>(parent,leaf)) {}
ClosedIndexedDbImage::~ClosedIndexedDbImage()=default;
void ClosedIndexedDbImage::Check() const { try { platform_->Verify(); } catch (...) { platform_->failed=true; throw; } }
void ClosedIndexedDbImage::CopyTo(const PrivateDirectory& parent,const std::string& leaf,const std::function<void()>& after_file) const {
  bool created=false;
  try {
    Check(); Leaf(leaf); parent.Verify();
    const auto target=parent.path()/leaf; Need(!Contains(platform_->parent->path(),target) && !Contains(target,platform_->parent->path()));
    parent.CreateChild(leaf); created=true; auto root=std::make_shared<PrivateDirectory>(target);
    std::map<fs::path,std::shared_ptr<PrivateDirectory>> directories{{{},root}};
    std::map<fs::path,std::vector<std::string>> expected{{{},{}}};
    struct TargetFile { fs::path relative; struct stat identity; const gbrowser::SensitiveBytes* data; };
    std::vector<TargetFile> files;
    const auto add_directory=[&](const fs::path& relative) {
      const auto found=directories.find(relative.parent_path()); Need(found!=directories.end());
      found->second->CreateChild(relative.filename().string()); expected[relative.parent_path()].push_back(relative.filename().string());
      Need(directories.emplace(relative,std::make_shared<PrivateDirectory>(target/relative)).second); expected.emplace(relative,std::vector<std::string>());
    };
    const auto add_file=[&](const fs::path& relative,const gbrowser::SensitiveBytes& contents) {
      Check(); const auto found=directories.find(relative.parent_path()); Need(found!=directories.end());
      const auto identity=WriteFile(*found->second,relative.filename().string(),contents); expected[relative.parent_path()].push_back(relative.filename().string());
      files.push_back({relative,identity,&contents}); if (after_file) after_file(); Check(); Same(identity,Named(*found->second,relative.filename().string()));
    };
    add_directory(platform_->database_leaf);
    for (const auto& file:platform_->image.files) add_file(fs::path(platform_->database_leaf)/file.name,file.contents);
    if (!platform_->directories.empty()) {
      for (const auto& directory:platform_->directories) add_directory(directory.relative.empty() ? fs::path(platform_->blob_leaf) : fs::path(platform_->blob_leaf)/directory.relative);
      for (const auto& file:platform_->files) add_file(fs::path(platform_->blob_leaf)/file.relative,file.data);
    }
    std::map<fs::path,struct stat> identities;
    for (const auto& [relative,directory]:directories) {
      auto& names=expected[relative]; std::sort(names.begin(),names.end()); Need(Names(*directory)==names && !fsync(directory->fd())); identities.emplace(relative,Directory(*directory));
    }
    for (const auto& file:files) { Check(); const auto directory=directories.at(file.relative.parent_path()); auto data=ReadFile(*directory,file.relative.filename().string(),file.identity); Need(data.bytes()==file.data->bytes()); }
    Check();
    for (const auto& [relative,directory]:directories) { Same(identities.at(relative),Directory(*directory)); Need(Names(*directory)==expected.at(relative)); }
    parent.Verify(); Need(!fsync(parent.fd()));
  } catch (...) { platform_->failed=true; if (created) throw StorageFailure(WriteOutcome::Unknown); throw; }
}
}
