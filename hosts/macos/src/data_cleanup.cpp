#include "data_cleanup.h"
#include "game_shortcuts.h"
#include "browser_policy.h"
#include "cache_disk.h"
#include "cache_record_model.h"
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <cstdio>
#include <fcntl.h>
#include <map>
#include <set>
#include <sys/event.h>
#include <climits>
#include <chrono>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace starryfish::mac {
namespace {
void Need(bool value){if(!value)throw StorageFailure();}
struct File {int fd;~File(){if(fd>=0)close(fd);}File(const File&)=delete;File(File&& other):fd(other.fd){other.fd=-1;}explicit File(int value):fd(value){Need(fd>=0);}};
struct Node {std::string name;struct stat identity{};std::vector<Node> children;};
void Identity(const struct stat& a,const struct stat& b,bool contents){
  Need(a.st_dev==b.st_dev && a.st_ino==b.st_ino && a.st_mode==b.st_mode && a.st_uid==b.st_uid);
  if(contents)Need(a.st_size==b.st_size && a.st_nlink==b.st_nlink &&
    a.st_mtimespec.tv_sec==b.st_mtimespec.tv_sec && a.st_mtimespec.tv_nsec==b.st_mtimespec.tv_nsec &&
    a.st_ctimespec.tv_sec==b.st_ctimespec.tv_sec && a.st_ctimespec.tv_nsec==b.st_ctimespec.tv_nsec);
}
struct stat Info(int fd){struct stat value{};Need(!fstat(fd,&value));return value;}
std::vector<std::string> Names(const PrivateDirectory& root){auto names=root.Entries();std::sort(names.begin(),names.end());return names;}
bool HeldLock(const std::string& relative){return relative=="catalogue.lock" || relative=="Components/owner.lock";}
void Lock(int fd){
  // Darwin flock and POSIX record locks conflict even on this descriptor.
  Need(!flock(fd,LOCK_EX|LOCK_NB));Need(!flock(fd,LOCK_UN));
  struct flock lock{};lock.l_type=F_WRLCK;lock.l_whence=SEEK_SET;Need(!fcntl(fd,F_SETLK,&lock));
}
Node Scan(const PrivateDirectory& root,size_t& count,size_t depth=0,const std::string& relative={}){
  Need(depth<=64);Node node;node.identity=Info(root.fd());
  Need(S_ISDIR(node.identity.st_mode) && node.identity.st_uid==getuid() && !(node.identity.st_mode&077));
  for(const auto& name:Names(root)){
    Need(++count<=240000);Node child;child.name=name;
    Need(!fstatat(root.fd(),name.c_str(),&child.identity,AT_SYMLINK_NOFOLLOW));
    Need(child.identity.st_dev==node.identity.st_dev && child.identity.st_uid==getuid() && !(child.identity.st_mode&077));
    const auto path=relative+name;
    if(S_ISDIR(child.identity.st_mode)){
      PrivateDirectory directory(root.path()/name);const auto expected=child.identity;
      child=Scan(directory,count,depth+1,path+'/');child.name=name;Identity(expected,child.identity,true);
    }else{
      Need(S_ISREG(child.identity.st_mode) && child.identity.st_nlink==1);
      File file(openat(root.fd(),name.c_str(),O_RDWR|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));
      Identity(child.identity,Info(file.fd),true);if(!HeldLock(path))Lock(file.fd);
    }
    node.children.push_back(std::move(child));
  }
  root.Verify();Identity(node.identity,Info(root.fd()),true);return node;
}
void Check(const PrivateDirectory& root,const Node& node,bool moved=false){
  root.Verify();Identity(node.identity,Info(root.fd()),!moved);
  std::vector<std::string> expected;for(const auto& child:node.children)expected.push_back(child.name);Need(Names(root)==expected);
  for(const auto& child:node.children){
    struct stat st{};Need(!fstatat(root.fd(),child.name.c_str(),&st,AT_SYMLINK_NOFOLLOW));Identity(child.identity,st,true);
    if(S_ISDIR(st.st_mode))Check(PrivateDirectory(root.path()/child.name),child);
  }
}
void Remove(const PrivateDirectory& root,const Node& node,const std::function<void(CleanupPoint)>& checkpoint,const std::string& relative={},bool held_locks=true){
  Identity(node.identity,Info(root.fd()),false);
  for(const auto& child:node.children){
    root.Verify();struct stat named{};Need(!fstatat(root.fd(),child.name.c_str(),&named,AT_SYMLINK_NOFOLLOW));Identity(child.identity,named,true);
    if(S_ISDIR(named.st_mode)){
      PrivateDirectory directory(root.path()/child.name);Remove(directory,child,checkpoint,relative+child.name+'/',held_locks);
      directory.Verify();Need(!unlinkat(root.fd(),child.name.c_str(),AT_REMOVEDIR));
    }else{
      File file(openat(root.fd(),child.name.c_str(),O_RDWR|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));
      Identity(child.identity,Info(file.fd),true);if(!held_locks || !HeldLock(relative+child.name))Lock(file.fd);
      Need(!fstatat(root.fd(),child.name.c_str(),&named,AT_SYMLINK_NOFOLLOW));Identity(child.identity,named,true);
      Need(!unlinkat(root.fd(),child.name.c_str(),0));
      if(checkpoint)checkpoint(CleanupPoint::FileRemoved);
    }
  }
  Need(root.Empty() && !fsync(root.fd()));root.Verify();
}
void RootOwnership(const PrivateDirectory& root,const ProfileStore& profiles,const ComponentStore* components){
  profiles.CheckCleanup(root);
  const std::map<std::string,std::vector<std::string>> states={
    {"window.state",{"SF-MAC-WINDOW-1\n"}},{"panes.state",{"SF-MAC-PANES-1\n"}},
    {"display.state",{"SF-MAC-DISPLAY-1\n"}},{"cache.state",{"STARRYFISH-CACHE-ON\n","STARRYFISH-CACHE-OFF\n"}},
    {"crop.state",{"SF-MAC-CROP-1\n","SF-MAC-CROP-2\n"}},{"helpers.state",{"SF-MAC-HELPERS-1\n"}}};
  for(const auto& name:root.Entries(16)){
    if(name=="owner" || name=="catalogue.lock" || name=="profiles.state" || name=="Profiles")continue;
    if(name=="Components"){Need(components);components->CheckCleanup(root);continue;}
    if(name=="preview-update.state"){
      const auto value=root.Read(name,7);
      Need(value=="AUTO\n" || value=="MANUAL\n");
      continue;
    }
    if(name=="skill-overlay.state"){
      const auto bytes=root.Read(name,4);
      Need(bytes && starryfish::browser::DecodeSkillOverlay(*bytes).has_value());
      continue;
    }
    if(name=="game-keys.state"){
      const auto bytes=root.Read(name,256);
      Need(bytes && gbrowser::characters::Encode(gbrowser::characters::Decode(*bytes))==*bytes);
      continue;
    }
    const auto state=states.find(name);Need(state!=states.end());const auto bytes=root.Read(name);Need(bytes.has_value());
    Need(std::any_of(state->second.begin(),state->second.end(),[&](const auto& magic){return bytes->rfind(magic,0)==0;}));
  }
}
void CacheOwnership(const PrivateDirectory& root){
  Need(root.Read("owner")=="StarryFish macOS public static cache v1\n");
  for(const auto& name:root.Entries()){
    if(name=="owner" || name=="cache.lock")continue;
    Need(name.size()==68 && name.substr(64)==".sfc" && name.substr(0,64).find_first_not_of("0123456789abcdef")==name.npos);
    const auto bytes=root.Read(name,gbrowser::cache::kBodyLimit+32768);Need(bytes.has_value());
    const auto entry=gbrowser::cache::DecodeRecord(*bytes,cache::Digest);Need(cache::Digest(entry.url)==name.substr(0,64));
  }
}

constexpr size_t InventoryLimit=64*1024*1024;
void Number(std::string& out,int64_t value){out+=std::to_string(value)+'\n';Need(out.size()<=InventoryLimit);}
void EncodeNode(std::string& out,const Node& node){
  Number(out,node.name.size());out+=node.name;
  const auto& s=node.identity;
  for(auto value:{int64_t(s.st_dev),int64_t(s.st_ino),int64_t(s.st_mode),int64_t(s.st_uid),int64_t(s.st_size),int64_t(s.st_nlink),
      int64_t(s.st_mtimespec.tv_sec),int64_t(s.st_mtimespec.tv_nsec),int64_t(s.st_ctimespec.tv_sec),int64_t(s.st_ctimespec.tv_nsec)})Number(out,value);
  Number(out,node.children.size());for(const auto& child:node.children)EncodeNode(out,child);
}
struct Decoder {
  const std::string& bytes;size_t at=0,count=0;
  int64_t Number(){const auto end=bytes.find('\n',at);Need(end!=bytes.npos && end-at<=20);int64_t value=0;
    auto result=std::from_chars(bytes.data()+at,bytes.data()+end,value);Need(result.ec==std::errc{} && result.ptr==bytes.data()+end && std::to_string(value)==bytes.substr(at,end-at));at=end+1;return value;}
  Node Read(size_t depth=0){
    Need(depth<=64 && ++count<=240001);Node node;auto length=Number();Need(length>=0 && length<=255 && size_t(length)<=bytes.size()-at);
    node.name=bytes.substr(at,length);at+=length;
    Need(depth?(!node.name.empty() && node.name!="." && node.name!=".." && node.name.find_first_of(std::string("/\0",2))==node.name.npos):node.name.empty());
    auto& s=node.identity;s.st_dev=Number();s.st_ino=Number();s.st_mode=Number();s.st_uid=Number();s.st_size=Number();s.st_nlink=Number();
    s.st_mtimespec.tv_sec=Number();s.st_mtimespec.tv_nsec=Number();s.st_ctimespec.tv_sec=Number();s.st_ctimespec.tv_nsec=Number();
    Need((S_ISDIR(s.st_mode) || S_ISREG(s.st_mode)) && s.st_uid==getuid() && !(s.st_mode&077));
    const auto children=Number();Need(children>=0 && children<=240000 && (S_ISDIR(s.st_mode) || children==0));
    for(int64_t i=0;i<children;++i){auto child=Read(depth+1);Need(node.children.empty() || node.children.back().name<child.name);node.children.push_back(std::move(child));}return node;
  }
};
std::string Inventory(const Node& node){std::string bytes="SF-MAC-CLEANUP-1\n";EncodeNode(bytes,node);return bytes;}
Node DecodeInventory(const std::string& bytes){
  constexpr std::string_view magic="SF-MAC-CLEANUP-1\n";Need(bytes.size()<=InventoryLimit && bytes.rfind(magic,0)==0);
  Decoder decoder{bytes,magic.size()};auto node=decoder.Read();Need(decoder.at==bytes.size() && S_ISDIR(node.identity.st_mode) && Inventory(node)==bytes);return node;
}
bool RemnantName(const std::string& name){constexpr std::string_view prefix="StarryFish-cleanup-";return name.size()==prefix.size()+32 && name.rfind(prefix,0)==0 && name.substr(prefix.size()).find_first_not_of("0123456789abcdef")==name.npos;}
Node Remaining(const PrivateDirectory& root,const Node& original){
  root.Verify();Node node;node.identity=Info(root.fd());Identity(original.identity,node.identity,false);
  for(const auto& name:Names(root)){
    const auto found=std::find_if(original.children.begin(),original.children.end(),[&](const auto& child){return child.name==name;});Need(found!=original.children.end());
    struct stat st{};Need(!fstatat(root.fd(),name.c_str(),&st,AT_SYMLINK_NOFOLLOW));Identity(found->identity,st,!S_ISDIR(st.st_mode));
    Node child;
    if(S_ISDIR(st.st_mode))child=Remaining(PrivateDirectory(root.path()/name),*found);
    else {File file(openat(root.fd(),name.c_str(),O_RDWR|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));Identity(st,Info(file.fd),true);Lock(file.fd);child.identity=st;}
    child.name=name;node.children.push_back(std::move(child));
  }
  root.Verify();Identity(node.identity,Info(root.fd()),true);return node;
}
File WriteInventory(const PrivateDirectory& root,const std::string& bytes,const std::string& leaf="inventory"){
  File file(openat(root.fd(),leaf.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));Need(!flock(file.fd,LOCK_EX|LOCK_NB));size_t offset=0;
  while(offset<bytes.size()){auto written=write(file.fd,bytes.data()+offset,bytes.size()-offset);if(written<0 && errno==EINTR)continue;Need(written>0);offset+=written;}
  Need(!fsync(file.fd) && !fsync(root.fd()));root.Verify();return file;
}
void FinishRemnant(const PrivateDirectory& journal,const PrivateDirectory& parent,const std::string& bytes){
  Need(Names(journal)==std::vector<std::string>{"inventory"} && journal.Read("inventory",InventoryLimit)==bytes);
  journal.Verify();parent.Verify();Need(!unlinkat(journal.fd(),"inventory",0) && !fsync(journal.fd()));
  journal.Verify();Need(!unlinkat(parent.fd(),journal.path().filename().c_str(),AT_REMOVEDIR) && !fsync(parent.fd()));
}

std::string Token(){unsigned char bytes[16];arc4random_buf(bytes,sizeof(bytes));std::string token;for(auto byte:bytes){token+="0123456789abcdef"[byte>>4];token+="0123456789abcdef"[byte&15];}return token;}
}
CleanupResult CleanupClosedData(const std::shared_ptr<PrivateDirectory>& root,const ProfileStore& profiles,
    const ComponentStore* components,const std::shared_ptr<PrivateDirectory>& cache_root,const std::function<void(CleanupPoint)>& checkpoint){
  CleanupResult result;
  try{
    Need(bool(root));RootOwnership(*root,profiles,components);
    std::vector<std::shared_ptr<PrivateDirectory>> roots{root};
    if(cache_root){
      Need(cache_root->path()!=root->path() && cache_root->path().string().rfind(root->path().string()+'/',0)!=0 && root->path().string().rfind(cache_root->path().string()+'/',0)!=0);
      CacheOwnership(*cache_root);roots.push_back(cache_root);
    }
    for(const auto& item:roots)result.remaining.push_back(item->path());
    std::vector<Node> plans;size_t count=0;for(const auto& item:roots)plans.push_back(Scan(*item,count));
    if(checkpoint)checkpoint(CleanupPoint::Prepared);
    RootOwnership(*root,profiles,components);if(cache_root)CacheOwnership(*cache_root);
    for(size_t i=0;i<roots.size();++i)Check(*roots[i],plans[i]);
    for(size_t i=0;i<roots.size();++i){
      auto& item=*roots[i];result.retained=item.path();auto parent=PrivateDirectory::OpenOwned(item.path().parent_path());
      const auto leaf=item.path().filename().string(),detached="StarryFish-cleanup-"+Token();
      item.Verify();parent->Verify();result.retained=item.path();
      const auto inventory=Inventory(plans[i]);DecodeInventory(inventory);
      parent->CreateChild(detached);result.retained=parent->path()/detached;result.remaining.push_back(result.retained);
      PrivateDirectory journal(result.retained);
      auto inventory_lock=WriteInventory(journal,inventory);Need(!fsync(parent->fd()));
      if(checkpoint)checkpoint(CleanupPoint::JournalPrepared);item.Verify();parent->Verify();journal.Verify();
      Need(!renameatx_np(parent->fd(),leaf.c_str(),journal.fd(),"data",RENAME_EXCL));
      result.started=true;result.retained=journal.path();result.remaining.front()=result.retained;result.remaining.pop_back();
      PrivateDirectory held(journal.path()/"data");Identity(plans[i].identity,Info(held.fd()),false);Need(!fsync(journal.fd()) && !fsync(parent->fd()));
      if(checkpoint)checkpoint(CleanupPoint::Detached);
      Need(journal.Read("inventory",InventoryLimit)==inventory);Check(held,plans[i],true);Remove(held,plans[i],checkpoint);
      held.Verify();Need(!unlinkat(journal.fd(),"data",AT_REMOVEDIR) && !fsync(journal.fd()));
      if(checkpoint)checkpoint(CleanupPoint::PayloadRemoved);
      FinishRemnant(journal,*parent,inventory);result.retained.clear();result.remaining.erase(result.remaining.begin());
    }
    result.complete=true;
  }catch(const std::exception&){}
  return result;
}

std::vector<std::filesystem::path> FindCleanupRemnants(const PrivateDirectory& parent){
  parent.Verify();std::vector<std::filesystem::path> result;
  for(const auto& name:Names(parent))if(RemnantName(name) || IsCleanupRequest(parent.path()/name)){
    if(RemnantName(name)){try{PrivateDirectory directory(parent.path()/name);if(directory.Read("transaction-owner"))continue;}catch(...){} }
    Need(result.size()<32);result.push_back(parent.path()/name);
  }
  return result;
}
CleanupResult ResumeCleanup(const std::filesystem::path& path,const std::function<void(CleanupPoint)>& checkpoint){
  CleanupResult result;result.retained=path;result.remaining={path};
  try{
    Need(RemnantName(path.filename().string()));PrivateDirectory journal(path);auto parent=PrivateDirectory::OpenOwned(path.parent_path());
    File inventory_lock(openat(journal.fd(),"inventory",O_RDWR|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));Need(!flock(inventory_lock.fd,LOCK_EX|LOCK_NB));
    struct stat named{};Need(!fstatat(journal.fd(),"inventory",&named,AT_SYMLINK_NOFOLLOW));Identity(named,Info(inventory_lock.fd),true);
    const auto bytes=journal.Read("inventory",InventoryLimit);Need(bytes.has_value());const auto original=DecodeInventory(*bytes);
    auto names=Names(journal);Need(names==std::vector<std::string>{"data","inventory"} || names==std::vector<std::string>{"inventory"});
    if(names.size()==2){
      PrivateDirectory data(path/"data");const auto remaining=Remaining(data,original);
      if(checkpoint)checkpoint(CleanupPoint::Prepared);
      Need(journal.Read("inventory",InventoryLimit)==bytes && Names(journal)==names);Check(data,remaining);result.started=true;
      Remove(data,remaining,checkpoint,{},false);data.Verify();Need(!unlinkat(journal.fd(),"data",AT_REMOVEDIR) && !fsync(journal.fd()));
    }
    if(checkpoint)checkpoint(CleanupPoint::PayloadRemoved);
    result.started=true;FinishRemnant(journal,*parent,*bytes);result.retained.clear();result.remaining.clear();result.complete=true;
  }catch(const std::exception&){}
  return result;
}

namespace {
struct Request {int64_t pid=0;std::filesystem::path root,cache;int64_t root_device=0,root_inode=0,cache_device=0,cache_inode=0;};
std::string RequestBytes(const Request& request){
  std::string out="SF-MAC-CLEANUP-REQUEST-1\n";Number(out,request.pid);
  for(const auto& path:{request.root,request.cache}){Number(out,path.string().size());out+=path.string();}
  for(auto value:{request.root_device,request.root_inode,request.cache_device,request.cache_inode})Number(out,value);return out;
}
Request ReadRequest(const std::string& bytes){
  constexpr std::string_view magic="SF-MAC-CLEANUP-REQUEST-1\n";Need(bytes.rfind(magic,0)==0);Decoder decoder{bytes,magic.size()};Request request;request.pid=decoder.Number();Need(request.pid>1 && request.pid<=INT_MAX);
  for(auto* path:{&request.root,&request.cache}){const auto length=decoder.Number();Need(length>0 && length<=4096 && size_t(length)<=bytes.size()-decoder.at);*path=bytes.substr(decoder.at,length);decoder.at+=length;Need(path->is_absolute() && path->string().find('\0')==std::string::npos);}
  request.root_device=decoder.Number();request.root_inode=decoder.Number();request.cache_device=decoder.Number();request.cache_inode=decoder.Number();
  Need(decoder.at==bytes.size() && RequestBytes(request)==bytes);return request;
}
}
std::filesystem::path PrepareCleanupRequest(const PrivateDirectory& root,const PrivateDirectory& cache_root){
  root.Verify();cache_root.Verify();const auto a=Info(root.fd()),b=Info(cache_root.fd());
  Request request{getpid(),root.path(),cache_root.path(),int64_t(a.st_dev),int64_t(a.st_ino),int64_t(b.st_dev),int64_t(b.st_ino)};
  const auto directory=PrivateDirectory::CreateUnder(root.path().parent_path(),"StarryFish-cleanup-request-"+Token());
  directory->CreateFile("request",RequestBytes(request));Need(!fsync(directory->fd()));auto parent=PrivateDirectory::OpenOwned(root.path().parent_path());Need(!fsync(parent->fd()));return directory->path();
}
namespace {
constexpr std::string_view CompleteMagic="SF-MAC-CLEANUP-COMPLETE-1\n";
struct Transaction {std::array<Node,2> trees;std::array<int64_t,2> device{},inode{};};
bool Exists(const PrivateDirectory& directory,const std::string& name){struct stat info{};if(!fstatat(directory.fd(),name.c_str(),&info,AT_SYMLINK_NOFOLLOW))return true;Need(errno==ENOENT);return false;}
std::filesystem::path JournalPath(const std::filesystem::path& ticket,const std::filesystem::path& source,size_t index){return source.parent_path()/("StarryFish-cleanup-"+cache::Digest(ticket.filename().string()+":"+std::to_string(index)).substr(0,32));}
std::string TransactionBytes(const Transaction& transaction,const std::string& request){
  std::string out="SF-MAC-CLEANUP-TRANSACTION-1\n"+cache::Digest(request)+'\n';
  for(size_t i=0;i<2;++i){const auto inventory=Inventory(transaction.trees[i]);Number(out,inventory.size());out+=inventory;Number(out,transaction.device[i]);Number(out,transaction.inode[i]);}
  Need(out.size()<=InventoryLimit);return out;
}
Transaction ReadTransaction(const std::string& bytes,const std::string& request){
  const std::string magic="SF-MAC-CLEANUP-TRANSACTION-1\n"+cache::Digest(request)+'\n';Need(bytes.rfind(magic,0)==0);Decoder decoder{bytes,magic.size()};Transaction transaction;
  for(size_t i=0;i<2;++i){const auto length=decoder.Number();Need(length>0 && size_t(length)<=InventoryLimit && size_t(length)<=bytes.size()-decoder.at);transaction.trees[i]=DecodeInventory(bytes.substr(decoder.at,length));decoder.at+=length;transaction.device[i]=decoder.Number();transaction.inode[i]=decoder.Number();}
  Need(decoder.at==bytes.size() && TransactionBytes(transaction,request)==bytes);return transaction;
}
std::string RootRecord(const Transaction& transaction,size_t index){return "SF-MAC-CLEANUP-ROOT-1\n"+cache::Digest(Inventory(transaction.trees[index]))+'\n'+std::to_string(transaction.device[index])+'\n'+std::to_string(transaction.inode[index])+'\n';}
std::string RootFile(size_t index,const std::string& suffix){return "root"+std::to_string(index)+'.'+suffix;}
bool Marked(const PrivateDirectory& ticket,size_t index,const std::string& suffix,const std::string& record){const auto value=ticket.Read(RootFile(index,suffix));if(!value)return false;Need(*value==record);return true;}
void Mark(const PrivateDirectory& ticket,size_t index,const std::string& suffix,const std::string& record){if(!Marked(ticket,index,suffix,record))ticket.CreateFile(RootFile(index,suffix),record);Need(!fsync(ticket.fd()));}
void JournalIdentity(const PrivateDirectory& journal,const Transaction& transaction,size_t index){const auto info=Info(journal.fd());Need(int64_t(info.st_dev)==transaction.device[index] && int64_t(info.st_ino)==transaction.inode[index]);journal.Verify();}
void MissingPayload(const std::filesystem::path& source,const Node& original){
  auto parent=PrivateDirectory::OpenOwned(source.parent_path());struct stat named{};
  if(!fstatat(parent->fd(),source.filename().c_str(),&named,AT_SYMLINK_NOFOLLOW))Need(named.st_dev!=original.identity.st_dev || named.st_ino!=original.identity.st_ino);
  else Need(errno==ENOENT);
}
struct Cancellation {std::string request;std::array<int64_t,2> device{},inode{};std::array<std::string,2> inventory_hash;std::string transaction_hash;};
std::string CancellationBytes(const Cancellation& cancel){
  std::string out="SF-MAC-CLEANUP-CANCEL-1\n";Number(out,cancel.request.size());out+=cancel.request;Number(out,cancel.transaction_hash.size());out+=cancel.transaction_hash;
  for(size_t i=0;i<2;++i){Number(out,cancel.device[i]);Number(out,cancel.inode[i]);Number(out,cancel.inventory_hash[i].size());out+=cancel.inventory_hash[i];}return out;
}
Cancellation ReadCancellation(const std::string& bytes){
  constexpr std::string_view magic="SF-MAC-CLEANUP-CANCEL-1\n";Need(bytes.rfind(magic,0)==0);Decoder decoder{bytes,magic.size()};Cancellation cancel;
  const auto length=decoder.Number();Need(length>0 && length<=16384 && size_t(length)<=bytes.size()-decoder.at);cancel.request=bytes.substr(decoder.at,length);decoder.at+=length;ReadRequest(cancel.request);const auto hash_size=decoder.Number();Need((hash_size==0 || hash_size==64) && size_t(hash_size)<=bytes.size()-decoder.at);cancel.transaction_hash=bytes.substr(decoder.at,hash_size);decoder.at+=hash_size;Need(cancel.transaction_hash.find_first_not_of("0123456789abcdef")==std::string::npos);
  for(size_t i=0;i<2;++i){cancel.device[i]=decoder.Number();cancel.inode[i]=decoder.Number();const auto size=decoder.Number();Need((size==0 || size==64) && size_t(size)<=bytes.size()-decoder.at);cancel.inventory_hash[i]=bytes.substr(decoder.at,size);decoder.at+=size;
    Need(size?cancel.inode[i] && cancel.inventory_hash[i].find_first_not_of("0123456789abcdef")==std::string::npos:(!cancel.device[i] && !cancel.inode[i]));}
  Need(decoder.at==bytes.size() && CancellationBytes(cancel)==bytes);return cancel;
}
std::string ReadApprovedRequest(const PrivateDirectory& ticket){
  if(const auto bytes=ticket.Read("request"))return *bytes;
  if(const auto cancelled=ticket.Read("cancel"))return ReadCancellation(*cancelled).request;
  const auto complete=ticket.Read("complete");Need(complete && complete->rfind(CompleteMagic,0)==0);return complete->substr(CompleteMagic.size());
}
void TicketNames(const PrivateDirectory& ticket){
  const std::set<std::string> allowed{"request","wait.state","transaction","root0.detached","root1.detached","root0.done","root1.done","complete","cancel"};
  for(const auto& name:ticket.Entries(16))Need(allowed.count(name));
}
void FinishTicket(const PrivateDirectory& ticket,const std::string& request){
  Need(ticket.Read("complete")==std::string(CompleteMagic)+request);TicketNames(ticket);
  std::optional<Transaction> transaction;if(const auto raw=ticket.Read("transaction",InventoryLimit))transaction=ReadTransaction(*raw,request);
  if(const auto value=ticket.Read("request"))Need(*value==request);
  if(const auto value=ticket.Read("wait.state")){Decoder decoder{*value};const auto pid=decoder.Number();Need(pid>1 && pid<=INT_MAX && decoder.at==value->size());}
  for(size_t i=0;i<2;++i)for(const auto* suffix:{"detached","done"})if(const auto value=ticket.Read(RootFile(i,suffix))){
    if(transaction)Need(*value==RootRecord(*transaction,i));
    else {constexpr std::string_view magic="SF-MAC-CLEANUP-ROOT-1\n";Need(value->rfind(magic,0)==0 && value->size()>magic.size()+65 && (*value)[magic.size()+64]=='\n' && value->substr(magic.size(),64).find_first_not_of("0123456789abcdef")==std::string::npos);Decoder decoder{*value,magic.size()+65};decoder.Number();decoder.Number();Need(decoder.at==value->size());}
  }
  for(const auto& name:Names(ticket))if(name!="complete"){Need(ticket.Read(name,name=="transaction"?InventoryLimit:65536).has_value());Need(!unlinkat(ticket.fd(),name.c_str(),0));}
  Need(!fsync(ticket.fd()));ticket.Verify();Need(ticket.Read("complete")==std::string(CompleteMagic)+request && !unlinkat(ticket.fd(),"complete",0) && !fsync(ticket.fd()));
  auto parent=PrivateDirectory::OpenOwned(ticket.path().parent_path());ticket.Verify();Need(!unlinkat(parent->fd(),ticket.path().filename().c_str(),AT_REMOVEDIR) && !fsync(parent->fd()));
}

void FinishJournal(const PrivateDirectory& journal,const std::string& owner,const std::string& inventory){
  for(const auto& name:Names(journal)){
    Need(name=="inventory" || name=="transaction-owner");Need(journal.Read(name,name=="inventory"?InventoryLimit:65536)==(name=="inventory"?inventory:owner));
    Need(!unlinkat(journal.fd(),name.c_str(),0));
  }
  Need(!fsync(journal.fd()) && journal.Empty());auto parent=PrivateDirectory::OpenOwned(journal.path().parent_path());journal.Verify();Need(!unlinkat(parent->fd(),journal.path().filename().c_str(),AT_REMOVEDIR) && !fsync(parent->fd()));
}
void WaitForExit(int64_t pid){
  Need(pid>1 && pid<=INT_MAX && pid!=getpid());File queue(kqueue());struct kevent change{};EV_SET(&change,pid,EVFILT_PROC,EV_ADD|EV_ENABLE|EV_ONESHOT,NOTE_EXIT,0,nullptr);
  if(kevent(queue.fd,&change,1,nullptr,0,nullptr)){Need(errno==ESRCH);return;}
  struct kevent event{};const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);int count;
  for(;;){const auto remaining=std::chrono::duration_cast<std::chrono::nanoseconds>(deadline-std::chrono::steady_clock::now()).count();Need(remaining>0);struct timespec timeout{remaining/1000000000,remaining%1000000000};count=kevent(queue.fd,nullptr,0,&event,1,&timeout);if(count>=0 || errno!=EINTR)break;}
  Need(count==1 && !(event.flags&EV_ERROR) && (event.fflags&NOTE_EXIT));
}
}
bool IsCleanupRequest(const std::filesystem::path& path){constexpr std::string_view prefix="StarryFish-cleanup-request-";const auto name=path.filename().string();return name.size()==prefix.size()+32 && name.rfind(prefix,0)==0 && name.substr(prefix.size()).find_first_not_of("0123456789abcdef")==name.npos;}
void PrepareCleanupRetry(const std::filesystem::path& path,const std::filesystem::path& expected_root,const std::filesystem::path& expected_cache){
  Need(IsCleanupRequest(path) && path.parent_path()==expected_root.parent_path());auto ticket=std::make_shared<PrivateDirectory>(path);TicketNames(*ticket);
  File lock(openat(ticket->fd(),Exists(*ticket,"request")?"request":Exists(*ticket,"cancel")?"cancel":"complete",O_RDWR|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));Need(!flock(lock.fd,LOCK_EX|LOCK_NB));const auto request=ReadRequest(ReadApprovedRequest(*ticket));Need(request.root==expected_root && request.cache==expected_cache);
  AtomicState wait(ticket,"wait.state");if(wait.bytes()){Decoder decoder{*wait.bytes()};const auto pid=decoder.Number();Need(pid>1 && pid<=INT_MAX && decoder.at==wait.bytes()->size());}wait.Save(std::to_string(getpid())+'\n');
}
CleanupResult CompleteCleanupRequest(const std::filesystem::path& path,const std::filesystem::path& expected_root,const std::filesystem::path& expected_cache,const std::function<void(CleanupPoint)>& checkpoint){
  CleanupResult result;result.retained=path;result.remaining={path};
  try{
    Need(IsCleanupRequest(path) && path.parent_path()==expected_root.parent_path());PrivateDirectory ticket(path);TicketNames(ticket);
    const bool has_request=Exists(ticket,"request");File lock(openat(ticket.fd(),has_request?"request":"complete",O_RDWR|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));Need(!flock(lock.fd,LOCK_EX|LOCK_NB));
    const auto bytes=ReadApprovedRequest(ticket);const auto request=ReadRequest(bytes);Need(request.root==expected_root && request.cache==expected_cache && expected_root!=expected_cache && expected_root.string().rfind(expected_cache.string()+'/',0)!=0 && expected_cache.string().rfind(expected_root.string()+'/',0)!=0);result.request_verified=true;
    int64_t pid=request.pid;if(const auto wait=ticket.Read("wait.state")){Decoder decoder{*wait};pid=decoder.Number();Need(decoder.at==wait->size());}
    WaitForExit(pid);ticket.Verify();Need(ReadApprovedRequest(ticket)==bytes);TicketNames(ticket);Need(!ticket.Read("cancel"));if(checkpoint)checkpoint(CleanupPoint::RequestReady);
    if(const auto complete=ticket.Read("complete")){Need(*complete==std::string(CompleteMagic)+bytes);result.started=true;FinishTicket(ticket,bytes);result.complete=true;result.retained.clear();result.remaining.clear();return result;}
    Need(has_request);const std::array<std::filesystem::path,2> sources{expected_root,expected_cache};
    const std::array<std::filesystem::path,2> paths{JournalPath(path,sources[0],0),JournalPath(path,sources[1],1)};
    result.remaining={path,sources[0],sources[1],paths[0],paths[1]};
    std::unique_ptr<ProfileStore> profiles;std::unique_ptr<ComponentStore> components;std::unique_ptr<File> cache_lock;
    std::array<std::shared_ptr<PrivateDirectory>,2> journals;std::array<std::unique_ptr<File>,2> journal_locks;
    Transaction transaction;auto raw=ticket.Read("transaction",InventoryLimit);
    if(!raw){
      Need(Names(ticket)==(ticket.Read("wait.state")?std::vector<std::string>{"request","wait.state"}:std::vector<std::string>{"request"}));
      std::array<std::shared_ptr<PrivateDirectory>,2> roots{std::make_shared<PrivateDirectory>(sources[0]),std::make_shared<PrivateDirectory>(sources[1])};
      const auto a=Info(roots[0]->fd()),b=Info(roots[1]->fd());Need(int64_t(a.st_dev)==request.root_device && int64_t(a.st_ino)==request.root_inode && int64_t(b.st_dev)==request.cache_device && int64_t(b.st_ino)==request.cache_inode);
      profiles=std::make_unique<ProfileStore>(sources[0]);components=std::make_unique<ComponentStore>(roots[0]);RootOwnership(*roots[0],*profiles,components.get());CacheOwnership(*roots[1]);
      size_t count=0;for(size_t i=0;i<2;++i)transaction.trees[i]=Scan(*roots[i],count);
      cache_lock=std::make_unique<File>(openat(roots[1]->fd(),"cache.lock",O_RDWR|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));Need(!flock(cache_lock->fd,LOCK_EX|LOCK_NB));
      for(size_t i=0;i<2;++i)Check(*roots[i],transaction.trees[i]);
      if(checkpoint)checkpoint(CleanupPoint::Prepared);
      for(size_t i=0;i<2;++i){Check(*roots[i],transaction.trees[i]);auto parent=PrivateDirectory::OpenOwned(paths[i].parent_path());parent->CreateChild(paths[i].filename().string());journals[i]=std::make_shared<PrivateDirectory>(paths[i]);
        const auto info=Info(journals[i]->fd());transaction.device[i]=info.st_dev;transaction.inode[i]=info.st_ino;
        journal_locks[i]=std::make_unique<File>(WriteInventory(*journals[i],Inventory(transaction.trees[i])));journals[i]->CreateFile("transaction-owner",path.filename().string()+'\n'+std::to_string(i)+'\n');Need(!fsync(journals[i]->fd()) && !fsync(parent->fd()));}
      raw=TransactionBytes(transaction,bytes);ReadTransaction(*raw,bytes);auto written=WriteInventory(ticket,*raw,"transaction");Need(!fsync(ticket.fd()));
      if(checkpoint)checkpoint(CleanupPoint::JournalPrepared);
    }else transaction=ReadTransaction(*raw,bytes);
    Need(int64_t(transaction.trees[0].identity.st_dev)==request.root_device && int64_t(transaction.trees[0].identity.st_ino)==request.root_inode && int64_t(transaction.trees[1].identity.st_dev)==request.cache_device && int64_t(transaction.trees[1].identity.st_ino)==request.cache_inode);
    std::array<std::shared_ptr<PrivateDirectory>,2> unstaged;
    for(size_t i=0;i<2;++i){
      const auto record=RootRecord(transaction,i);auto parent=PrivateDirectory::OpenOwned(paths[i].parent_path());const bool done=Marked(ticket,i,"done",record),detached=Marked(ticket,i,"detached",record);Need(!done || detached);result.started|=detached;
      if(!journals[i] && Exists(*parent,paths[i].filename().string()))journals[i]=std::make_shared<PrivateDirectory>(paths[i]);
      if(!journals[i]){Need(done);continue;}JournalIdentity(*journals[i],transaction,i);
      if(done){Need(!Exists(*journals[i],"data"));continue;}
      Need(journals[i]->Read("inventory",InventoryLimit)==Inventory(transaction.trees[i]) && journals[i]->Read("transaction-owner")==path.filename().string()+'\n'+std::to_string(i)+'\n');
      if(Exists(*journals[i],"data")){Remaining(PrivateDirectory(paths[i]/"data"),transaction.trees[i]);continue;}
      if(detached){MissingPayload(sources[i],transaction.trees[i]);continue;}
      unstaged[i]=std::make_shared<PrivateDirectory>(sources[i]);Check(*unstaged[i],transaction.trees[i]);
      if(i==0 && !profiles){profiles=std::make_unique<ProfileStore>(sources[0]);components=std::make_unique<ComponentStore>(unstaged[i]);RootOwnership(*unstaged[i],*profiles,components.get());}
      if(i==1 && !cache_lock){cache_lock=std::make_unique<File>(openat(unstaged[i]->fd(),"cache.lock",O_RDWR|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));Need(!flock(cache_lock->fd,LOCK_EX|LOCK_NB));CacheOwnership(*unstaged[i]);}
      Check(*unstaged[i],transaction.trees[i]);
    }
    for(size_t i=0;i<2;++i){
      const auto record=RootRecord(transaction,i);auto parent=PrivateDirectory::OpenOwned(paths[i].parent_path());const bool done=Marked(ticket,i,"done",record),detached=Marked(ticket,i,"detached",record);Need(!done || detached);result.started|=detached;
      if(!journals[i] && Exists(*parent,paths[i].filename().string()))journals[i]=std::make_shared<PrivateDirectory>(paths[i]);
      if(!journals[i]){Need(done);continue;}JournalIdentity(*journals[i],transaction,i);
      if(!journal_locks[i] && journals[i]->Read("inventory",InventoryLimit)){journal_locks[i]=std::make_unique<File>(openat(journals[i]->fd(),"inventory",O_RDWR|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));Need(!flock(journal_locks[i]->fd,LOCK_EX|LOCK_NB));}
      if(done){Need(!Exists(*journals[i],"data"));continue;}
      Need(journals[i]->Read("inventory",InventoryLimit)==Inventory(transaction.trees[i]) && journals[i]->Read("transaction-owner")==path.filename().string()+'\n'+std::to_string(i)+'\n');
      const auto names=Names(*journals[i]);Need(names==std::vector<std::string>{"data","inventory","transaction-owner"} || names==std::vector<std::string>{"inventory","transaction-owner"});
      if(!Exists(*journals[i],"data")){
        if(detached){MissingPayload(sources[i],transaction.trees[i]);continue;}
        auto root=unstaged[i];Need(bool(root));Check(*root,transaction.trees[i]);root->Verify();JournalIdentity(*journals[i],transaction,i);
        Need(!renameatx_np(parent->fd(),sources[i].filename().c_str(),journals[i]->fd(),"data",RENAME_EXCL) && !fsync(journals[i]->fd()) && !fsync(parent->fd()));result.started=true;
      }
      PrivateDirectory data(paths[i]/"data");Identity(transaction.trees[i].identity,Info(data.fd()),false);Mark(ticket,i,"detached",record);
      if(checkpoint)checkpoint(CleanupPoint::Detached);
    }
    // No source path is used after both roots are isolated. New roots are unrelated.
    components.reset();profiles.reset();cache_lock.reset();
    for(size_t i=0;i<2;++i)if(!Marked(ticket,i,"done",RootRecord(transaction,i)) && Exists(*journals[i],"data"))Remaining(PrivateDirectory(paths[i]/"data"),transaction.trees[i]);
    Need(ticket.Read("transaction",InventoryLimit)==raw && ReadApprovedRequest(ticket)==bytes);TicketNames(ticket);
    for(size_t i=0;i<2;++i){
      const auto record=RootRecord(transaction,i),owner=path.filename().string()+'\n'+std::to_string(i)+'\n';
      if(!Marked(ticket,i,"done",record)){
        Need(Marked(ticket,i,"detached",record));JournalIdentity(*journals[i],transaction,i);
        if(Exists(*journals[i],"data")){PrivateDirectory data(paths[i]/"data");const auto remaining=Remaining(data,transaction.trees[i]);Check(data,remaining);Remove(data,remaining,checkpoint,{},false);data.Verify();Need(!unlinkat(journals[i]->fd(),"data",AT_REMOVEDIR) && !fsync(journals[i]->fd()));}
        MissingPayload(sources[i],transaction.trees[i]);result.started=true;if(checkpoint)checkpoint(CleanupPoint::PayloadRemoved);MissingPayload(sources[i],transaction.trees[i]);Mark(ticket,i,"done",record);if(checkpoint)checkpoint(CleanupPoint::RootCommitted);
      }
      if(journals[i]){JournalIdentity(*journals[i],transaction,i);FinishJournal(*journals[i],owner,Inventory(transaction.trees[i]));journals[i].reset();journal_locks[i].reset();}
    }
    ticket.CreateFile("complete",std::string(CompleteMagic)+bytes);Need(!fsync(ticket.fd()));if(checkpoint)checkpoint(CleanupPoint::TransactionCommitted);FinishTicket(ticket,bytes);result.complete=true;result.retained.clear();result.remaining.clear();
  }catch(const std::exception&){result.complete=false;}
  return result;
}
CleanupResult CancelUnstartedCleanup(const std::filesystem::path& path,const std::filesystem::path& expected_root,const std::filesystem::path& expected_cache,const std::function<void(CleanupPoint)>& checkpoint){
  CleanupResult result;result.retained=path;result.remaining={path};
  try{
    Need(IsCleanupRequest(path) && path.parent_path()==expected_root.parent_path());PrivateDirectory ticket(path);TicketNames(ticket);
    File lock(openat(ticket.fd(),Exists(ticket,"request")?"request":"cancel",O_RDWR|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));Need(!flock(lock.fd,LOCK_EX|LOCK_NB));
    const auto bytes=ReadApprovedRequest(ticket);const auto request=ReadRequest(bytes);Need(request.root==expected_root && request.cache==expected_cache && expected_root!=expected_cache && expected_root.string().rfind(expected_cache.string()+'/',0)!=0 && expected_cache.string().rfind(expected_root.string()+'/',0)!=0);result.request_verified=true;
    int64_t pid=request.pid;if(const auto wait=ticket.Read("wait.state")){Decoder decoder{*wait};pid=decoder.Number();Need(decoder.at==wait->size());}WaitForExit(pid);
    ticket.Verify();Need(ReadApprovedRequest(ticket)==bytes);TicketNames(ticket);if(checkpoint)checkpoint(CleanupPoint::RequestReady);
    Need(!ticket.Read("complete") && !ticket.Read("root0.detached") && !ticket.Read("root1.detached") && !ticket.Read("root0.done") && !ticket.Read("root1.done"));
    const std::array<std::filesystem::path,2> sources{expected_root,expected_cache};
    const std::array<std::filesystem::path,2> paths{JournalPath(path,sources[0],0),JournalPath(path,sources[1],1)};
    result.remaining={path,paths[0],paths[1]};Cancellation cancellation;std::optional<Transaction> transaction;
    const auto raw_transaction=ticket.Read("transaction",InventoryLimit);if(raw_transaction)transaction=ReadTransaction(*raw_transaction,bytes);
    std::array<std::shared_ptr<PrivateDirectory>,2> journals;std::array<std::unique_ptr<File>,2> inventory_locks;
    const auto record=ticket.Read("cancel");
    if(record){cancellation=ReadCancellation(*record);Need(cancellation.request==bytes && (!raw_transaction || cancellation.transaction_hash==cache::Digest(*raw_transaction)));}
    else{
      cancellation.request=bytes;cancellation.transaction_hash=raw_transaction?cache::Digest(*raw_transaction):"";
      PrivateDirectory root(expected_root),cache_root(expected_cache);const auto a=Info(root.fd()),b=Info(cache_root.fd());
      Need(int64_t(a.st_dev)==request.root_device && int64_t(a.st_ino)==request.root_inode && int64_t(b.st_dev)==request.cache_device && int64_t(b.st_ino)==request.cache_inode && root.Read("owner")=="StarryFish macOS profiles v1\n" && cache_root.Read("owner")=="StarryFish macOS public static cache v1\n");
      for(size_t i=0;i<2;++i){auto parent=PrivateDirectory::OpenOwned(paths[i].parent_path());if(!Exists(*parent,paths[i].filename().string())){Need(!transaction);continue;}
        journals[i]=std::make_shared<PrivateDirectory>(paths[i]);Need(Names(*journals[i])==std::vector<std::string>{"inventory","transaction-owner"});
        const auto inventory=journals[i]->Read("inventory",InventoryLimit);Need(inventory.has_value());const auto tree=DecodeInventory(*inventory);const auto info=Info(journals[i]->fd());
        const auto device=i?request.cache_device:request.root_device,inode=i?request.cache_inode:request.root_inode;
        Need(int64_t(tree.identity.st_dev)==device && int64_t(tree.identity.st_ino)==inode && journals[i]->Read("transaction-owner")==path.filename().string()+'\n'+std::to_string(i)+'\n');
        if(transaction){JournalIdentity(*journals[i],*transaction,i);Need(*inventory==Inventory(transaction->trees[i]));}
        cancellation.device[i]=info.st_dev;cancellation.inode[i]=info.st_ino;cancellation.inventory_hash[i]=cache::Digest(*inventory);
      }
    }
    // Validate every remaining metadata object before removing any of them.
    for(size_t i=0;i<2;++i){auto parent=PrivateDirectory::OpenOwned(paths[i].parent_path());const bool exists=Exists(*parent,paths[i].filename().string());
      if(!cancellation.inode[i]){Need(!exists);continue;}if(!exists){Need(record.has_value());continue;}
      if(!journals[i])journals[i]=std::make_shared<PrivateDirectory>(paths[i]);const auto info=Info(journals[i]->fd());Need(int64_t(info.st_dev)==cancellation.device[i] && int64_t(info.st_ino)==cancellation.inode[i]);
      for(const auto& name:Names(*journals[i])){
        Need(name=="inventory" || name=="transaction-owner");
        if(name=="inventory"){const auto inventory=journals[i]->Read(name,InventoryLimit);Need(inventory && cache::Digest(*inventory)==cancellation.inventory_hash[i]);DecodeInventory(*inventory);inventory_locks[i]=std::make_unique<File>(openat(journals[i]->fd(),name.c_str(),O_RDWR|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));Need(!flock(inventory_locks[i]->fd,LOCK_EX|LOCK_NB));}
        else Need(journals[i]->Read(name)==path.filename().string()+'\n'+std::to_string(i)+'\n');
      }
    }
    if(const auto wait=ticket.Read("wait.state")){Decoder decoder{*wait};const auto value=decoder.Number();Need(value>1 && value<=INT_MAX && decoder.at==wait->size());}
    Need(ReadApprovedRequest(ticket)==bytes);TicketNames(ticket);
    if(!record){ticket.CreateFile("cancel",CancellationBytes(cancellation));Need(!fsync(ticket.fd()));}if(checkpoint)checkpoint(CleanupPoint::CancelCommitted);
    result.started=true;
    for(size_t i=0;i<2;++i)if(journals[i]){
      for(const auto& name:Names(*journals[i])){Need(name=="inventory" || name=="transaction-owner");Need(!unlinkat(journals[i]->fd(),name.c_str(),0));}
      Need(journals[i]->Empty() && !fsync(journals[i]->fd()));auto parent=PrivateDirectory::OpenOwned(paths[i].parent_path());journals[i]->Verify();Need(!unlinkat(parent->fd(),paths[i].filename().c_str(),AT_REMOVEDIR) && !fsync(parent->fd()));
      if(checkpoint)checkpoint(CleanupPoint::CancelJournalRemoved);
    }
    for(const auto& name:Names(ticket))if(name!="cancel"){Need(name=="request" || name=="transaction" || name=="wait.state");Need(!unlinkat(ticket.fd(),name.c_str(),0));Need(!fsync(ticket.fd()));if(checkpoint)checkpoint(CleanupPoint::CancelRecordRemoved);}
    ticket.Verify();Need(ticket.Read("cancel")==CancellationBytes(cancellation) && !unlinkat(ticket.fd(),"cancel",0) && !fsync(ticket.fd()));auto parent=PrivateDirectory::OpenOwned(path.parent_path());ticket.Verify();Need(!unlinkat(parent->fd(),path.filename().c_str(),AT_REMOVEDIR) && !fsync(parent->fd()));
    result.complete=true;result.retained.clear();result.remaining.clear();
  }catch(const std::exception&){result.complete=false;}
  return result;
}
}
