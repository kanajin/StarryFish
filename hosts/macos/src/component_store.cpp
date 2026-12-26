#include "extension_version.h"
#include "component_store.h"
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <set>
#include <sstream>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace starryfish::mac {
namespace {
constexpr size_t ContentLimit=32*1024*1024,ArchiveLimit=64*1024*1024;
constexpr const char* Roles[]={"tarou","arcarum-dungeon"};
constexpr char Owner[]="StarryFish macOS helper components v1\n";
void Need(bool ok){if(!ok)throw StorageFailure();}
struct File {int fd;~File(){if(fd>=0)close(fd);}};
bool Hex(const std::string& text,size_t size){return text.size()==size && text.find_first_not_of("0123456789abcdef")==text.npos;}
struct Pair {
  std::string token,source;
  struct Role {std::string archive,tree,version;};
  std::array<Role,2> roles;
};
std::string Encode(const Pair& pair){std::string out=std::string(pair.source.empty()?"SF-MAC-HELPER-PAIR-1\n":"SF-MAC-HELPER-PAIR-2\n")+pair.token+"\n";for(const auto& role:pair.roles)out+=role.archive+" "+role.tree+" "+role.version+"\n";if(!pair.source.empty())out+=pair.source+"\n";return out;}
Pair Decode(const std::string& bytes){std::istringstream in(bytes);std::string version;Pair pair;Need(bool(in>>version>>pair.token) && (version=="SF-MAC-HELPER-PAIR-1" || version=="SF-MAC-HELPER-PAIR-2") && Hex(pair.token,32));
  for(auto& role:pair.roles)Need(bool(in>>role.archive>>role.tree>>role.version) && Hex(role.archive,64) && Hex(role.tree,64) && role.version.size()<=23);
  if(version=="SF-MAC-HELPER-PAIR-2")Need(bool(in>>pair.source) && Hex(pair.source,64));
  Need(Encode(pair)==bytes);return pair;
}
struct Transition {std::string old_hash,record;Pair pair;};
Transition DecodeTransition(const std::string& bytes){
  const std::string prefix="SF-MAC-HELPER-PENDING-1\n";Need(bytes.rfind(prefix,0)==0 && bytes.size()>prefix.size()+65);
  Transition value{bytes.substr(prefix.size(),64),bytes.substr(prefix.size()+65),{}};
  Need(Hex(value.old_hash,64) && bytes[prefix.size()+64]=='\n');value.pair=Decode(value.record);return value;
}
std::string Token(){unsigned char bytes[16];arc4random_buf(bytes,sizeof(bytes));std::string out;for(auto c:bytes){out+="0123456789abcdef"[c>>4];out+="0123456789abcdef"[c&15];}return out;}
void Regular(int fd){struct stat st{};Need(fd>=0 && !fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_nlink==1 && st.st_uid==getuid() && !(st.st_mode&077));}
void Write(const PrivateDirectory& directory,const std::string& leaf,const std::string& bytes){
  Need(!leaf.empty() && leaf.find_first_of("/\\\0",0,3)==leaf.npos && leaf!="." && leaf!="..");directory.Verify();
  File file{openat(directory.fd(),leaf.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600)};Regular(file.fd);
  try {size_t at=0;while(at<bytes.size()){const auto count=write(file.fd,bytes.data()+at,bytes.size()-at);if(count<0 && errno==EINTR)continue;Need(count>0);at+=count;}
    Need(!fsync(file.fd) && !fsync(directory.fd()));directory.Verify();
  }catch(...){throw StorageFailure(WriteOutcome::Unknown);}
}
std::string Read(const PrivateDirectory& directory,const std::string& leaf,size_t limit){
  directory.Verify();File file{openat(directory.fd(),leaf.c_str(),O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC)};Regular(file.fd);struct stat before{},after{},current{};
  Need(!fstat(file.fd,&before) && before.st_size>=0 && static_cast<uint64_t>(before.st_size)<=limit);std::string bytes(static_cast<size_t>(before.st_size),'\0');size_t at=0;
  while(at<bytes.size()){const auto count=read(file.fd,bytes.data()+at,bytes.size()-at);if(count<0 && errno==EINTR)continue;Need(count>0);at+=count;}char extra;Need(read(file.fd,&extra,1)==0);Regular(file.fd);
  Need(!fstat(file.fd,&after) && !fstatat(directory.fd(),leaf.c_str(),&current,AT_SYMLINK_NOFOLLOW) && before.st_dev==after.st_dev && before.st_ino==after.st_ino &&
      before.st_size==after.st_size && before.st_mtimespec.tv_sec==after.st_mtimespec.tv_sec && before.st_mtimespec.tv_nsec==after.st_mtimespec.tv_nsec &&
      after.st_dev==current.st_dev && after.st_ino==current.st_ino);directory.Verify();return bytes;
}
bool Exists(const PrivateDirectory& root,const std::string& leaf){struct stat st{};if(!fstatat(root.fd(),leaf.c_str(),&st,AT_SYMLINK_NOFOLLOW))return true;Need(errno==ENOENT);return false;}
void WriteFiles(std::shared_ptr<PrivateDirectory> root,const std::map<std::string,std::string>& files){
  for(const auto& [name,bytes]:files){auto directory=root;size_t start=0;
    for(;;){const auto slash=name.find('/',start);const auto leaf=name.substr(start,slash-start);if(slash==name.npos){Write(*directory,leaf,bytes);break;}
      directory->Verify();if(mkdirat(directory->fd(),leaf.c_str(),0700))Need(errno==EEXIST);
      Need(!fsync(directory->fd()));directory=std::make_shared<PrivateDirectory>(directory->path()/leaf);start=slash+1;
    }
  }
}
void Scan(std::shared_ptr<PrivateDirectory> root,const std::string& prefix,std::map<std::string,std::string>& files,size_t& total,size_t& nodes,size_t depth=0){
  Need(depth<=16);for(const auto& name:root->Entries(2048)){Need(++nodes<=8192);struct stat st{};Need(!fstatat(root->fd(),name.c_str(),&st,AT_SYMLINK_NOFOLLOW));
    if(S_ISDIR(st.st_mode))Scan(std::make_shared<PrivateDirectory>(root->path()/name),prefix+name+"/",files,total,nodes,depth+1);
    else {Need(files.size()<1024 && total<=ContentLimit);auto bytes=Read(*root,name,ContentLimit-total);total+=bytes.size();Need(files.emplace(prefix+name,std::move(bytes)).second);}
  }root->Verify();
}
std::string VerifyPair(std::shared_ptr<PrivateDirectory> root,const std::string& expected={},HelperAssets* assets=nullptr){
  const auto record=root->Read("generation.state");Need(bool(record) && (expected.empty() || *record==expected));const auto pair=Decode(*record);
  std::set<std::string> wanted={"generation.state","tarou","arcarum-dungeon","tarou.zip","arcarum-dungeon.zip"};
  if(!pair.source.empty()){wanted.insert("source.json");Need(HelperDigest(Read(*root,"source.json",16384))==pair.source);}
  const auto entries=root->Entries(7);Need(std::set<std::string>(entries.begin(),entries.end())==wanted);
  for(size_t index=0;index<2;++index){auto directory=std::make_shared<PrivateDirectory>(root->path()/Roles[index]);std::map<std::string,std::string> files;size_t total=0,nodes=0;Scan(directory,"",files,total,nodes);
    auto checked=CheckHelperFiles(std::move(files),index==0?HelperRole::Tarou:HelperRole::Arcarum);
    Need(checked.tree_sha256==pair.roles[index].tree && checked.version==pair.roles[index].version && HelperDigest(Read(*root,std::string(Roles[index])+".zip",ArchiveLimit))==pair.roles[index].archive);
    if(assets)for(const auto& [name,bytes]:checked.files)(*assets)[index].insert(name);
  }root->Verify();return *record;
}
}
ComponentStore::ComponentStore(std::shared_ptr<PrivateDirectory> application,std::function<void(Checkpoint)> checkpoint):checkpoint_(std::move(checkpoint)){
  root_=PrivateDirectory::CreateUnder(application->path(),"Components");
  if(root_->Empty())root_->CreateFile("owner.state",Owner);
  Need(root_->Read("owner.state")==Owner);
  lock_=openat(root_->fd(),"owner.lock",O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
  try {Regular(lock_);struct stat st{};Need(!fstat(lock_,&st) && !st.st_size && !flock(lock_,LOCK_EX|LOCK_NB));device_=st.st_dev;inode_=st.st_ino;
    selection_=std::make_unique<AtomicState>(root_,"selection.state");pending_=std::make_unique<AtomicState>(root_,"pending.state");previous_=std::make_unique<AtomicState>(root_,"previous.state");Verify();
  }catch(...){if(lock_>=0)close(lock_);lock_=-1;throw;}
}
ComponentStore::~ComponentStore(){if(lock_>=0)close(lock_);}
void ComponentStore::CheckCleanup(const PrivateDirectory& application) const {
  application.Verify();Need(root_->path()==application.path()/"Components");Verify();
  for(const auto& name:root_->Entries(256)){
    if(name=="owner.state" || name=="owner.lock" || name=="selection.state" || name=="pending.state" || name=="previous.state")continue;
    Need(name=="Current" || (name.rfind("stage-",0)==0 && Hex(name.substr(6),32)));
    const auto record=VerifyPair(std::make_shared<PrivateDirectory>(root_->path()/name));
    if(name=="Current")Need(selection_->bytes()==record);
    else Need(Decode(record).token==name.substr(6));
  }
}
void ComponentStore::Verify() const {root_->Verify();Regular(lock_);struct stat st{};Need(!fstatat(root_->fd(),"owner.lock",&st,AT_SYMLINK_NOFOLLOW) && static_cast<uint64_t>(st.st_dev)==device_ && st.st_ino==inode_ && root_->Read("owner.state")==Owner);
  Need(root_->Read("selection.state")==selection_->bytes() && root_->Read("pending.state")==pending_->bytes() && root_->Read("previous.state")==previous_->bytes());
}
bool ComponentStore::pending() const{return pending_->bytes() && *pending_->bytes()!="NONE\n";}
std::array<std::filesystem::path,2> ComponentStore::CurrentPaths(HelperAssets* assets, std::string* tarou_tree) const {
  if(assets)*assets={};
  if(tarou_tree)tarou_tree->clear();
  Verify();if(!selection_->bytes()){Need(!Exists(*root_,"Current"));return {};}
  HelperAssets checked;
  const auto record = VerifyPair(std::make_shared<PrivateDirectory>(root_->path()/"Current"),*selection_->bytes(),&checked);
  Verify();
  if(assets)*assets=std::move(checked);
  if(tarou_tree)*tarou_tree=Decode(record).roles[0].tree;
  return {root_->path()/"Current/tarou",root_->path()/"Current/arcarum-dungeon"};
}
std::string ComponentStore::InstalledTarouVersion() const {
  Need(!pending() && !CurrentPaths()[0].empty());
  return Decode(*selection_->bytes()).roles[0].version;
}
void ComponentStore::PrepareTarouUpdate(const std::string& archive, const std::string& source_record) {
  const auto installed = browser::ParseExtensionVersion(InstalledTarouVersion());
  const auto next = browser::ParseExtensionVersion(InspectHelperArchive(archive, HelperRole::Tarou).version);
  Need(installed && next && *next > *installed && !source_record.empty());
  // Stage an ordinary pair so that existing recovery, path identity and rollback
  // apply unchanged. The other helper must match the selected generation exactly.
  const auto current = Decode(*selection_->bytes());
  PrivateDirectory directory(root_->path()/"Current");
  const auto other = Read(directory, "arcarum-dungeon.zip", ArchiveLimit);
  Need(HelperDigest(other) == current.roles[1].archive);
  const auto retained = InspectHelperArchive(other, HelperRole::Arcarum);
  Need(retained.tree_sha256 == current.roles[1].tree && retained.version == current.roles[1].version);
  PrepareArchiveBytes({archive, other}, source_record);
}
void ComponentStore::PrepareLocalPair(const std::array<std::filesystem::path,2>& archives){
  Verify();Need(!pending());CurrentPaths();
  std::array<std::string,2> raw;for(size_t i=0;i<2;++i)raw[i]=ReadHelperArchive(archives[i]);PrepareArchiveBytes(raw);
}
std::shared_ptr<PrivateDirectory> ComponentStore::PreviousPair() const{
  Verify();Need(!pending());CurrentPaths();
  if(!previous_->bytes() || *previous_->bytes()=="NONE\n")return {};
  const auto transition=DecodeTransition(*previous_->bytes());Need(selection_->bytes()==transition.record && transition.old_hash!=HelperDigest("NONE\n"));
  auto directory=std::make_shared<PrivateDirectory>(root_->path()/("stage-"+transition.pair.token));
  Need(HelperDigest(VerifyPair(directory))==transition.old_hash);Verify();return directory;
}
std::optional<std::array<std::string,2>> ComponentStore::PreviousVersions() const{
  const auto directory=PreviousPair();if(!directory)return {};
  const auto record=directory->Read("generation.state");Need(record && HelperDigest(*record)==DecodeTransition(*previous_->bytes()).old_hash);
  const auto pair=Decode(*record);return std::array<std::string,2>{pair.roles[0].version,pair.roles[1].version};
}
void ComponentStore::PreparePreviousPair(){
  const auto directory=PreviousPair();Need(bool(directory));
  const auto record=directory->Read("generation.state");Need(record && HelperDigest(*record)==DecodeTransition(*previous_->bytes()).old_hash);const auto pair=Decode(*record);
  std::array<std::string,2> raw;for(size_t i=0;i<2;++i){raw[i]=Read(*directory,std::string(Roles[i])+".zip",ArchiveLimit);Need(HelperDigest(raw[i])==pair.roles[i].archive);}
  const auto source=pair.source.empty()?"":Read(*directory,"source.json",16384);
  Need(pair.source.empty() || HelperDigest(source)==pair.source);
  PrepareArchiveBytes(raw,source);
}
void ComponentStore::PrepareArchiveBytes(const std::array<std::string,2>& raw,const std::string& source_record){
  Verify();Need(!pending() && source_record.size()<=16384);CurrentPaths();
  std::array<HelperPackage,2> packages;Pair pair;pair.token=Token();
  if(!source_record.empty())pair.source=HelperDigest(source_record);
  for(size_t index=0;index<2;++index){packages[index]=InspectHelperArchive(raw[index],index==0?HelperRole::Tarou:HelperRole::Arcarum);
    pair.roles[index]={packages[index].archive_sha256,packages[index].tree_sha256,packages[index].version};}
  if(selection_->bytes()){
    const auto current=Decode(*selection_->bytes());
    if(current.source==pair.source && std::equal(current.roles.begin(),current.roles.end(),pair.roles.begin(),[](const auto& a,const auto& b){return a.archive==b.archive && a.tree==b.tree && a.version==b.version;}))return;
  }
  Need(root_->Entries(40).size()<36);
  const auto stage="stage-"+pair.token;root_->CreateChild(stage);auto directory=std::make_shared<PrivateDirectory>(root_->path()/stage);
  for(size_t index=0;index<2;++index){directory->CreateChild(Roles[index]);auto role=std::make_shared<PrivateDirectory>(directory->path()/Roles[index]);WriteFiles(role,packages[index].files);Write(*directory,std::string(Roles[index])+".zip",raw[index]);}
  if(!source_record.empty())Write(*directory,"source.json",source_record);
  const auto record=Encode(pair);directory->CreateFile("generation.state",record);VerifyPair(directory,record);Verify();
  const auto old=selection_->bytes().value_or("NONE\n");pending_->Save("SF-MAC-HELPER-PENDING-1\n"+HelperDigest(old)+"\n"+record);
  if(checkpoint_)checkpoint_(Checkpoint::Prepared);
}
void ComponentStore::ApplyPendingBeforeBrowserStart(){
  Verify();if(!pending()){CurrentPaths();return;}
  const auto bytes=*pending_->bytes();const auto transition=DecodeTransition(bytes);
  const auto& old_hash=transition.old_hash;const auto& record=transition.record;const auto& pair=transition.pair;const auto stage="stage-"+pair.token;
  const auto selected=selection_->bytes().value_or("NONE\n");Need(HelperDigest(selected)==old_hash || selected==record);
  const bool initial=old_hash==HelperDigest("NONE\n");auto current=Exists(*root_,"Current")?std::make_shared<PrivateDirectory>(root_->path()/"Current"):nullptr;
  const auto current_record=current?VerifyPair(current):"NONE\n";
  if(current_record!=record){
    Need(HelperDigest(current_record)==old_hash && selected==current_record);auto candidate=std::make_shared<PrivateDirectory>(root_->path()/stage);VerifyPair(candidate,record);Verify();
    const int result=renameatx_np(root_->fd(),stage.c_str(),root_->fd(),"Current",current?RENAME_SWAP:RENAME_EXCL);
    if(result)throw StorageFailure(WriteOutcome::Unknown);
    try {Need(!fsync(root_->fd()));Verify();}catch(...){throw StorageFailure(WriteOutcome::Unknown);}
    if(checkpoint_)checkpoint_(Checkpoint::Exchanged);
  }
  VerifyPair(std::make_shared<PrivateDirectory>(root_->path()/"Current"),record);
  if(initial)Need(!Exists(*root_,stage));else Need(HelperDigest(VerifyPair(std::make_shared<PrivateDirectory>(root_->path()/stage)))==old_hash);
  selection_->Save(record);if(checkpoint_)checkpoint_(Checkpoint::Selected);
  previous_->Save(initial?"NONE\n":bytes);if(checkpoint_)checkpoint_(Checkpoint::PreviousRecorded);
  pending_->Save("NONE\n");Verify();
}
}
