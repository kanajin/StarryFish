#include "local_store.h"
#include "profile_stage.h"
#include "profile_stage_contract.h"
#include <fstream>
#include <iostream>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
using starryfish::mac::ProfileStore;
using gbrowser::NewProfileStage;
using gbrowser::SensitiveBytes;
using gbrowser::BackupBytes;
namespace {
void Check(bool value) { if (!value) throw std::runtime_error("synthetic profile stage check failed"); }
template<class F> void Rejected(F operation) {
  bool rejected=false; try {operation();} catch(const std::exception&){rejected=true;} Check(rejected);
}
struct Temporary {
  fs::path root;
  Temporary(){char value[]="/private/tmp/sf-profile-stage-XXXXXX";auto result=mkdtemp(value);Check(result);root=result;}
  ~Temporary(){chmod(root.c_str(),0700);fs::remove_all(root);} // Only this fixture's fresh private root.
};
void Write(const fs::path& path,const std::string& data){std::ofstream out(path,std::ios::binary);out<<data;out.close();Check(bool(out));chmod(path.c_str(),0600);}
fs::path Pending(const fs::path& root){
  std::vector<fs::path> entries;for(const auto& entry:fs::directory_iterator(root/"PendingProfiles"))entries.push_back(entry.path());
  Check(entries.size()==1);return entries.front();
}
const auto prepare=[](NewProfileStage& stage){stage.Write("state/value",SensitiveBytes(BackupBytes{1,2,3}));};
const auto verify=[](const NewProfileStage& stage){return stage.Read("state/value").bytes()==BackupBytes({1,2,3});};
}
int main(int argc,char** argv){try{
  if(argc==4 && std::string(argv[1])=="--interrupt"){
    starryfish::mac::PrivateDirectory root(argv[2]);
    Check(root.Read("stage-synthetic")=="StarryFish profile stage synthetic v1\n");
    const bool after_seal=std::string(argv[3])=="sealed";
    Check(after_seal || std::string(argv[3])=="prepared");
    ProfileStore store(root.path());
    store.CreatePrepared("interrupted",[&](NewProfileStage& stage){prepare(stage);if(!after_seal)_exit(87);},
      [&](const NewProfileStage& stage)->bool{Check(verify(stage));_exit(87);});
    return 89;
  }
  Check(argc==1);
  size_t cases=0;
  {
    Temporary temp;ProfileStore store(temp.root);const auto selected=store.selected();size_t serial=0;
    gbrowser::checks::ProfileStageContract(Check,[&](auto make,auto check){
      const auto before=store.profiles().size();
      store.CreatePrepared("synthetic-"+std::to_string(++serial),make,check);
      Check(store.selected()==selected && store.profiles().size()==before+1);
    });++cases;
  }
  for(const std::string kind:{"extra-file","extra-dir","symlink","hardlink","tamper","missing","permissions","executable","root-swap","owner","browser","destination-exists"}){
    Temporary temp;const auto root=temp.root;std::string selected;
    {
      ProfileStore store(root);selected=store.selected();
      Rejected([&]{store.CreatePrepared("rejected",prepare,[&](const NewProfileStage& stage){
        Check(verify(stage));auto pending=Pending(root);auto file=pending/"state/value";
        if(kind=="extra-file")Write(pending/"unexpected","synthetic");
        if(kind=="extra-dir")fs::create_directory(pending/"unexpected");
        if(kind=="symlink"){fs::rename(file,pending/"saved");fs::create_symlink(pending/"saved",file);}
        if(kind=="hardlink")fs::create_hard_link(file,pending/"alias");
        if(kind=="tamper")Write(file,"different");
        if(kind=="missing")fs::remove(file);
        if(kind=="permissions")chmod(file.c_str(),0644);
        if(kind=="executable")chmod(file.c_str(),0700);
        if(kind=="root-swap"){fs::rename(pending,pending.string()+"-held");fs::create_directory(pending);chmod(pending.c_str(),0700);}
        if(kind=="owner")Write(pending/"owner","changed");
        if(kind=="browser")Write(pending/"Browser/Preferences","not a restore adapter");
        if(kind=="destination-exists"){
          const auto destination=root/"Profiles"/pending.filename();fs::create_directory(destination);chmod(destination.c_str(),0700);
          Write(destination/"unrelated","keep-unrelated");
        }
        return true;
      });});
      Check(store.selected()==selected && store.profiles().size()==1);
      Check(!fs::is_empty(root/"PendingProfiles"));
      if(kind=="destination-exists")Check(fs::file_size(root/"Profiles"/Pending(root).filename()/"unrelated")==14);
    }
    ProfileStore reopened(root);Check(reopened.selected()==selected && reopened.profiles().size()==1);++cases;
  }
  for(const auto* reserved:{"owner","OWNER/child","Browser/Preferences"}){
    Temporary temp;ProfileStore store(temp.root);
    Rejected([&]{store.CreatePrepared("reserved",[&](NewProfileStage& stage){stage.Write(reserved,SensitiveBytes(BackupBytes{1}));},[](const auto&){return true;});});
    Check(store.profiles().size()==1);++cases;
  }
  {
    Temporary temp;ProfileStore store(temp.root);const auto selected=store.selected();
    Rejected([&]{store.CreatePrepared("",prepare,verify);});
    Rejected([&]{store.CreatePrepared("默认资料",prepare,verify);});
    Rejected([&]{store.CreatePrepared("missing",{},verify);});
    Rejected([&]{store.CreatePrepared("missing",prepare,{});});
    Check(!fs::exists(temp.root/"PendingProfiles"));
    std::function<bool(const NewProfileStage&)> checker=verify;
    const auto created=store.CreatePrepared("good",[&](NewProfileStage& stage){
      checker=[](const NewProfileStage&){return false;};prepare(stage);
      Rejected([&]{store.Create("nested");});
      Rejected([&]{store.Rename(selected,"changed");});
      Rejected([&]{store.CreatePrepared("nested",prepare,verify);});
    },checker);
    Check(store.selected()==selected && store.profiles().size()==2 && store.profiles()[1].id==created);
    Check(fs::is_empty(temp.root/"PendingProfiles"));
    const auto file=store.OpenProfile(created)->path()/"state/value";struct stat st{};
    Check(!stat(file.c_str(),&st) && (st.st_mode&0777)==0600);
    ++cases;
  }
  {
    Temporary temp;const auto root=temp.root;std::string selected;
    {
      ProfileStore store(root);selected=store.selected();bool unknown=false;
      try{store.CreatePrepared("commit-fails",prepare,[&](const NewProfileStage& stage){
        Check(verify(stage));Check(!chmod(root.c_str(),0500));return true;
      });}catch(const starryfish::mac::StorageFailure& failure){unknown=failure.outcome==starryfish::mac::WriteOutcome::Unknown;}
      Check(!chmod(root.c_str(),0700));Check(unknown);
      Check(store.selected()==selected && store.profiles().size()==1 && fs::is_empty(root/"PendingProfiles"));
      Check(std::distance(fs::directory_iterator(root/"Profiles"),fs::directory_iterator{})==2);
    }
    ProfileStore reopened(root);Check(reopened.selected()==selected && reopened.profiles().size()==1);++cases;
  }
  for(bool after_seal:{false,true}){
    Temporary temp;std::string selected;
    {ProfileStore initial(temp.root);selected=initial.selected();}
    starryfish::mac::PrivateDirectory(temp.root).CreateFile("stage-synthetic","StarryFish profile stage synthetic v1\n");
    const auto executable=fs::absolute(argv[0]);
    const auto child=fork();Check(child>=0);
    if(child==0){
      execl(executable.c_str(),executable.c_str(),"--interrupt",temp.root.c_str(),after_seal?"sealed":"prepared",nullptr);
      _exit(88);
    }
    int status=0;Check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==87);
    ProfileStore reopened(temp.root);Check(reopened.selected()==selected && reopened.profiles().size()==1);
    Check(fs::exists(Pending(temp.root)/"state/value"));++cases;
  }
  std::cout<<"PASS "<<cases<<" profile publication groups: shared limits, poisoned stages, identity, metadata, callback ownership, interrupted staging and catalogue failure; browser NOT_STARTED\n";
  return 0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}}
