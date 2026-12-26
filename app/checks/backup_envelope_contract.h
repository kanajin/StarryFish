#pragma once
#include "backup.h"
#include <algorithm>
#include <stdexcept>

namespace gbrowser::checks {
template<class Require> void BackupEnvelopeContract(Require require){
  const auto reject=[&](auto action){bool failed=false;try{action();}catch(const std::exception&){failed=true;}require(failed);};
  SensitiveBytes password(BackupBytes{'s','y','n','t','h','e','t','i','c',0,'p','a','s','s'});
  SensitiveBytes payload(BackupBytes{0,1,2,3,0xff,0xe4,0xb8,0xad});
  const auto sealed=SealBackup(payload,password),second=SealBackup(payload,password);
  require(sealed.size()==payload.bytes().size()+68 && sealed!=second);
  const auto saved=sealed;require(OpenBackup(sealed,password).bytes()==payload.bytes() && sealed==saved);
  for(size_t index:{size_t(0),size_t(8),size_t(12),size_t(16),size_t(20),size_t(24),size_t(40),size_t(52),size_t(68)}){
    auto changed=sealed;changed[index]^=1;reject([&]{OpenBackup(changed,password);});
  }
  auto short_packet=sealed;short_packet.pop_back();reject([&]{OpenBackup(short_packet,password);});
  auto long_packet=sealed;long_packet.push_back(0);reject([&]{OpenBackup(long_packet,password);});
  SensitiveBytes wrong(BackupBytes{'w','r','o','n','g'}),empty(BackupBytes{}),oversize(BackupBytes(1025,0));
  reject([&]{OpenBackup(sealed,wrong);});reject([&]{SealBackup(payload,empty);});reject([&]{SealBackup(payload,oversize);});
  reject([&]{SealBackup(empty,password);});reject([&]{OpenBackup({},password);});
  SensitiveBytes maximum_password(BackupBytes(1024,0));
  require(OpenBackup(SealBackup(payload,maximum_password),maximum_password).bytes()==payload.bytes());
  SensitiveBytes maximum(BackupBytes(kBackupPayloadLimit,0x5a));
  require(OpenBackup(SealBackup(maximum,password),password).bytes()==maximum.bytes());
  SensitiveBytes too_large(BackupBytes(kBackupPayloadLimit+1,0x5a));reject([&]{SealBackup(too_large,password);});
  BackupBytes original{1,2,3};SensitiveBytes moved(std::move(original));require(original.empty());
  SensitiveBytes destination(BackupBytes{9});destination=std::move(moved);require(moved.bytes().empty() && destination.bytes()==BackupBytes({1,2,3}));
}
}
