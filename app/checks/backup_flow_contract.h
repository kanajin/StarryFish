#pragma once
#include "../src/backup_capture.h"
#include "../src/backup_rekey.h"
#include "../src/backup_preview.h"
#include <fstream>
#include <stdexcept>

namespace gbrowser::checks {
namespace backup_fixture {
inline void Need(bool value) { if (!value) throw std::runtime_error("synthetic backup contract failed"); }
struct State {
  bool live=false, invalid=false;
  size_t released=0, captures=0, restored=0;
  uint8_t generation=7;
};
class Lease final : public BackupCaptureLease {
 public:
  Lease(Profile profile, BackupPlan plan, std::shared_ptr<State> state)
      : profile_(std::move(profile)),plan_(std::move(plan)),state_(std::move(state)),generation_(state_->generation) {state_->live=true;}
  ~Lease() override {state_->live=false;++state_->released;}
  Profile profile() const override {return profile_;}
  void Check(const BackupPlan& plan) const override {
    Need(state_->live && !state_->invalid && plan.include_login()==plan_.include_login() &&
        plan.settings_only()==plan_.settings_only() && plan.sources().size()==plan_.sources().size());
    for(size_t i=0;i<plan.sources().size();++i){const auto& a=plan.sources()[i];const auto& b=plan_.sources()[i];Need(a.kind==b.kind && a.id==b.id && a.schema==b.schema);}
  }
  uint8_t generation() const {return generation_;}
 private:
  Profile profile_;
  BackupPlan plan_;
  std::shared_ptr<State> state_;
  uint8_t generation_;
};
inline void Validate(const BackupBytes& bytes, BackupSourceKind kind, bool login) {
  Need(bytes.size()==4 && bytes[0]==0x53 && bytes[1]==static_cast<uint8_t>(kind) && bytes[2]==uint8_t(login) &&
      bytes[3]>=1 && bytes[3]<=20 && (kind!=BackupSourceKind::GbfSession || login));
}
struct Fixture {
  std::shared_ptr<State> state=std::make_shared<State>();
  Profile profile{"p-0123456789abcdef0123456789abcdef",L"synthetic-document"};
  std::vector<BackupSource> sources{{BackupSourceKind::BrowserSettings,"gbrowser",1},
      {BackupSourceKind::GbfSession,"gbf",1},{BackupSourceKind::Extension,"extension",1},{BackupSourceKind::Script,"script",1}};
  BackupPlan Plan(bool login=true) const {
    std::vector<BackupAdapter> capabilities;for(const auto& source:sources)capabilities.push_back({source,true,true,true,true});
    return MakeBackupPlan({sources[2],sources[3]},capabilities,login,true);
  }
  AcquireBackupCapture Acquire() const {
    return [state=state](const Profile& profile,const BackupPlan& plan){return std::make_unique<Lease>(profile,plan,state);};
  }
  std::vector<BackupCaptureAdapter> Capture() const {
    std::vector<BackupCaptureAdapter> result;
    for(const auto& source:sources)result.push_back({{source,true,true,true,true},
      [state=state,source](const BackupCaptureLease& lease,bool login){
        Need(state->live);++state->captures;const auto generation=dynamic_cast<const Lease&>(lease).generation();
        BackupBytes bytes{0x53,static_cast<uint8_t>(source.kind),uint8_t(login),generation};Validate(bytes,source.kind,login);return SensitiveBytes(std::move(bytes));
      },[source](const SensitiveBytes& data,const BackupCaptureLease& lease,bool login){
        Validate(data.bytes(),source.kind,login);return data.bytes()[3]==dynamic_cast<const Lease&>(lease).generation();
      }});
    return result;
  }
  std::vector<BackupRestoreAdapter> Restore() const {
    std::vector<BackupRestoreAdapter> result;
    for(const auto& source:sources)result.push_back({{source,true,true,true,true},
      [state=state,source](const SensitiveBytes& data,NewProfileStage& stage,bool login){
        Validate(data.bytes(),source.kind,login);++state->restored;stage.Write("logical/"+source.id+".bin",data);
      },[source](const SensitiveBytes& data,const NewProfileStage& stage,bool login){
        Validate(data.bytes(),source.kind,login);return stage.Read("logical/"+source.id+".bin").bytes()==data.bytes();
      },[source](const SensitiveBytes& data,bool login){Validate(data.bytes(),source.kind,login);}});
    return result;
  }
};
}
template<class Require>
void BackupFlowContract(Require require,const std::filesystem::path& root,const BackupProfilePublisher& publisher) {
  namespace fs=std::filesystem;
  using backup_fixture::Fixture;
  const auto rejects=[&](auto operation){bool rejected=false;try{operation();}catch(const std::exception&){rejected=true;}require(rejected);};
  size_t serial=0;
  const auto path=[&]{return root/("flow-"+std::to_string(++serial)+".gbrbak");};
  const auto password=[] {return SensitiveBytes(BackupBytes{'s','y','n','t','h','e','t','i','c',0,'p','a','s','s'});};
  const auto secret=password();Fixture fixture;const auto plan=fixture.Plan();
  auto capture=fixture.Capture();auto restore=fixture.Restore();
  const auto first=path();
  {
    auto held=password();auto prepared=PrepareBackupExport(fixture.profile,first,held,plan,capture,restore,fixture.Acquire());
    require(!fs::exists(first) && !fixture.state->live && fixture.state->released==1 && fixture.state->captures==4);
    require(prepared.summary().records.size()==4 && prepared.summary().include_login);
    held=SensitiveBytes(BackupBytes{1});fixture.state->generation=8;
    prepared.Save();rejects([&]{prepared.Save();});require(fixture.state->captures==4);
  }
  const auto plaintext=LoadBackupFile(first,secret);const auto document=DecodeBackupDocument(plaintext);
  require(document.records.size()==4);for(const auto& record:document.records)require(record.data.bytes()[3]==7);
  const auto unchanged=path();
  {auto discarded=PrepareBackupExport(fixture.profile,unchanged,secret,plan,capture,restore,fixture.Acquire());(void)discarded;}
  require(!fs::exists(unchanged));
  {
    const auto occupied=path();auto prepared=PrepareBackupExport(fixture.profile,occupied,secret,plan,capture,restore,fixture.Acquire());
    {std::ofstream out(occupied);out<<"synthetic existing file";}
    rejects([&]{prepared.Save();});require(fs::file_size(occupied)==23);
    fs::remove(occupied);rejects([&]{prepared.Save();});require(!fs::exists(occupied));
  }
  {
    const auto destination=path();const auto captures=fixture.state->captures;
    auto missing=capture;missing.back().capture={};
    rejects([&]{(void)PrepareBackupExport(fixture.profile,destination,secret,plan,missing,restore,fixture.Acquire());});
    auto missing_restore=restore;missing_restore.back().verify={};
    rejects([&]{(void)PrepareBackupExport(fixture.profile,destination,secret,plan,capture,missing_restore,fixture.Acquire());});
    rejects([&]{(void)PrepareBackupExport(fixture.profile,destination,SensitiveBytes(BackupBytes{}),plan,capture,restore,fixture.Acquire());});
    require(!fs::exists(destination) && fixture.state->captures==captures && !fixture.state->live);
    fixture.state->invalid=true;
    rejects([&]{(void)PrepareBackupExport(fixture.profile,destination,secret,plan,capture,restore,fixture.Acquire());});
    fixture.state->invalid=false;require(!fs::exists(destination) && !fixture.state->live);
    auto interrupted=capture;const auto original=interrupted.front().capture;
    interrupted.front().capture=[&,original](const auto& lease,bool login){auto data=original(lease,login);fixture.state->invalid=true;return data;};
    rejects([&]{(void)PrepareBackupExport(fixture.profile,destination,secret,plan,interrupted,restore,fixture.Acquire());});
    fixture.state->invalid=false;require(!fs::exists(destination) && !fixture.state->live);
    const AcquireBackupCapture wrong=[&](const Profile& expected,const BackupPlan& chosen){
      auto changed=expected;changed.name=L"different-profile";return std::make_unique<backup_fixture::Lease>(changed,chosen,fixture.state);
    };
    rejects([&]{(void)PrepareBackupExport(fixture.profile,destination,secret,plan,capture,restore,wrong);});
    require(!fs::exists(destination) && !fixture.state->live);
  }
  {
    auto old=restore;size_t obsolete=0,current=0;
    for(auto& adapter:old)adapter.prepare=[&](const auto&,auto&,bool){++obsolete;throw std::runtime_error("obsolete adapter");};
    auto prepared=PrepareBackupImport(first,secret,plan,old);
    require(prepared.summary().records.size()==4 && obsolete==0);
    auto actual=fixture.Restore();
    for(auto& adapter:actual){const auto original=adapter.prepare;adapter.prepare=[&,original](const auto& data,auto& stage,bool login){++current;original(data,stage,login);};}
    const auto original=actual.front().prepare;
    actual.front().prepare=[&,original](const auto& data,auto& stage,bool login){actual.clear();original(data,stage,login);};
    const auto copy=path();SaveBackupFile(copy,plaintext,secret);
    auto owned=PrepareBackupImport(copy,secret,plan,restore);fs::remove(copy);
    const auto snapshot=owned.Publish(publisher,restore,L"owned-snapshot");require(IsProfileId(snapshot.id));
    const auto result=prepared.Publish(publisher,actual,L"current-adapters");
    require(result.name==L"current-adapters" && IsProfileId(result.id) && obsolete==0 && current==4);
    rejects([&]{prepared.Publish(publisher,restore,L"again");});
  }
  {
    auto prepared=PrepareBackupImport(first,secret,plan,restore);std::optional<std::wstring> target=L"fixed-target";
    auto current=restore;const auto validate=current.front().validate;
    current.front().validate=[&,validate](const auto& data,bool login){target=L"changed-target";validate(data,login);};
    require(prepared.Publish(publisher,current,target).name==L"fixed-target");
  }
  for(int fault=0;fault<4;++fault){
    auto prepared=PrepareBackupImport(first,secret,plan,restore);auto current=restore;
    if(fault==0)current.back().prepare={};
    if(fault==1)current.back().capability.restore_with_login=false;
    if(fault==2)current.front().validate=[](const auto&,bool){throw std::runtime_error("incompatible schema");};
    size_t called=0;BackupProfilePublisher observed=[&](const auto& name,const auto& prepare,const auto& verify){++called;return publisher(name,prepare,verify);};
    if(fault==3)observed={};
    rejects([&]{prepared.Publish(observed,current,L"preflight-rejected");});require(called==0);
    rejects([&]{prepared.Publish(publisher,restore,L"cannot-retry");});
  }
  {
    auto prepared=PrepareBackupImport(first,secret,plan,restore);
    BackupProfilePublisher inconsistent=[](const auto&,const auto&,const auto&){return Profile{"invalid",L"wrong"};};
    rejects([&]{prepared.Publish(inconsistent,restore,L"expected");});
    rejects([&]{prepared.Publish(publisher,restore,L"cannot-retry");});
  }
  {
    auto prepared=PrepareBackupImport(first,secret,plan,restore);auto failed=restore;
    failed.back().verify=[](const auto&,const auto&,bool){return false;};
    rejects([&]{prepared.Publish(publisher,failed,L"verify-failed");});
    rejects([&]{prepared.Publish(publisher,restore,L"cannot-retry");});
  }
  {
    auto prepared=PrepareBackupImport(first,secret,plan,restore);auto reentrant=restore;bool rejected=false;
    const auto validate=reentrant.front().validate;
    reentrant.front().validate=[&,validate](const auto& data,bool login){
      try{prepared.Publish(publisher,restore,L"nested-import");}catch(const std::exception&){rejected=true;}validate(data,login);
    };
    prepared.Publish(publisher,reentrant,L"single-import");require(rejected);
  }
  {
    const auto file=path();const auto without=fixture.Plan(false);
    ExportBackupProfile(fixture.profile,file,secret,without,capture,restore,fixture.Acquire());
    auto prepared=PrepareBackupImport(file,secret,without,restore);
    require(!prepared.summary().include_login && prepared.summary().records.size()==3);
    prepared.Publish(publisher,restore,L"without-login");
    rejects([&]{(void)PrepareBackupImport(file,secret,plan,restore);});
  }
  {
    const auto output=path();const SensitiveBytes next(BackupBytes{'n','e','w'});
    auto rekey=PrepareBackupRekey(first,output,secret,next);require(!fs::exists(output));
    rekey.Save();rejects([&]{rekey.Save();});require(LoadBackupFile(output,next).bytes()==plaintext.bytes());
    rejects([&]{(void)LoadBackupFile(output,secret);});require(LoadBackupFile(first,secret).bytes()==plaintext.bytes());
    require(InspectBackupFile(output,next).find(L"synthetic-document")!=std::wstring::npos);
  }
}
}
