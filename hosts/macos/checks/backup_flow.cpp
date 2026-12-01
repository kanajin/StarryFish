#include "backup_flow_contract.h"
#include "backup_profile.h"
#include "profile_text.h"
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>

namespace fs=std::filesystem;
namespace {
void Check(bool value){if(!value)throw std::runtime_error("synthetic native backup flow check failed");}
template<class F>void Rejected(F operation){bool rejected=false;try{operation();}catch(const std::exception&){rejected=true;}Check(rejected);}
struct Temporary{
  fs::path root;
  Temporary(){char name[]="/private/tmp/sf-backup-flow-XXXXXX";auto value=mkdtemp(name);Check(value);root=value;}
  ~Temporary(){fs::remove_all(root);} // Only this test's newly created synthetic tree.
};
}
int main(){try{
  Temporary temporary;
  starryfish::mac::PrivateDirectory parent(temporary.root);parent.CreateChild("Data");parent.CreateChild("Exports");
  starryfish::mac::ProfileStore store(temporary.root/"Data");const auto selected=store.selected();
  gbrowser::BackupProfilePublisher publisher=[&](const std::wstring& name,const auto& prepare,const auto& verify){
    const auto id=store.CreatePrepared(gbrowser::WideToUtf8(name),prepare,verify);
    Check(store.selected()==selected);return gbrowser::Profile{id,name};
  };
  gbrowser::checks::BackupFlowContract(Check,temporary.root/"Exports",publisher);
  const auto successful=store.profiles().size();Check(successful==6 && store.selected()==selected);
  gbrowser::checks::backup_fixture::Fixture fixture;
  const auto source=temporary.root/"Exports/native.gbrbak";
  const gbrowser::SensitiveBytes password(gbrowser::BackupBytes{'s','y','n','t','h','e','t','i','c'});
  const auto plan=fixture.Plan();const auto adapters=fixture.Restore();
  gbrowser::ExportBackupProfile(fixture.profile,source,password,plan,fixture.Capture(),adapters,fixture.Acquire());
  auto prepared=gbrowser::PrepareBackupImport(source,password,plan,adapters);
  const auto restored=starryfish::mac::PublishBackupImport(prepared,store,adapters,L"native-import");
  Check(store.selected()==selected && store.profiles().size()==successful+1);
  const auto directory=store.OpenProfile(restored.id);
  Check(starryfish::mac::PrivateDirectory(directory->path()/"logical").Read("gbf.bin")==std::string("\x53\x02\x01\x07",4));
  Rejected([&]{starryfish::mac::PublishBackupImport(prepared,store,adapters,L"again");});
  auto invalid=gbrowser::PrepareBackupImport(source,password,plan,adapters);
  Rejected([&]{starryfish::mac::PublishBackupImport(invalid,store,adapters,L" leading space");});
  Rejected([&]{starryfish::mac::PublishBackupImport(invalid,store,adapters,L"cannot-retry");});
  Check(store.profiles().size()==successful+1 && store.selected()==selected);
  std::cout<<"PASS shared export/import/rekey confirmation, immutable lease, current adapters, fixed names and single attempts; native publication preserves selection; synthetic logical data only\n";
  return 0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}}
