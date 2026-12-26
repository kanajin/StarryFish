#pragma once
#include "../src/backup_data.h"
#include "../src/profile_text.h"
#include <algorithm>
#include <stdexcept>

namespace gbrowser::checks {
template<class Require>
void BackupDataContract(Require require) {
  const auto rejects = [&](auto operation) {
    bool rejected = false; try { operation(); } catch (const std::exception&) { rejected = true; }
    require(rejected);
  };
  const std::string unicode = "\xe8\xb5\x84\xe6\x96\x99\xf0\x9f\x8c\x9f";
  for (const auto& value : {std::string{}, std::string("ASCII"), unicode, std::string("\xef\xbb\xbf"),
      std::string("\xef\xbb\xbf\xef\xbb\xbf"), std::string("\xef\xbf\xbe\xef\xbf\xbf\xf4\x8f\xbf\xbf"), std::string("a\0b",3)})
    require(WideToUtf8(Utf8ToWide(value)) == value);
  for (const auto& value : {std::string("\x80"), std::string("\xc0\xaf"), std::string("\xed\xa0\x80"),
      std::string("\xf4\x90\x80\x80"), std::string("\xe4\xb8"), std::string("\xff")})
    rejects([&] { (void)Utf8ToWide(value); });
  const auto emoji = Utf8ToWide("\xf0\x9f\x8c\x9f");
  std::wstring boundary; for (int i = 0; i < 32; ++i) boundary += emoji;
  ValidateProfileName(boundary); rejects([&] { ValidateProfileName(boundary + L"x"); });
  ValidateProfileName(std::wstring(64,L'a')); ValidateProfileName(L" leading and trailing ");
  for (const auto& value : {std::wstring{}, std::wstring(65,L'a'), std::wstring(L"  "),
      std::wstring(1,0), std::wstring(1,0x1f), std::wstring(1,0x7f), std::wstring(1,0x9f),
      std::wstring(1,0xd800), std::wstring(1,0xdc00)})
    rejects([&] { ValidateProfileName(value); });
  if constexpr (sizeof(wchar_t) > 2) {
    rejects([&] { ValidateProfileName(std::wstring(1,static_cast<wchar_t>(0x110000))); });
    rejects([&] { (void)WideToUtf8(std::wstring(1,static_cast<wchar_t>(0x110000))); });
  }
  for (const auto value : {wchar_t(0xd800),wchar_t(0xdc00)})
    rejects([&] { (void)WideToUtf8(std::wstring(1,value)); });
  const BackupSource settings{BackupSourceKind::BrowserSettings,"gbrowser",1};
  const BackupSource session{BackupSourceKind::GbfSession,"gbf",1};
  const BackupSource extension{BackupSourceKind::Extension,"extension",1};
  const BackupSource script{BackupSourceKind::Script,"script",1};
  std::vector<BackupAdapter> adapters;
  for (const auto& source : {settings,session,extension,script}) adapters.push_back({source,true,true,true,true});
  const auto plan = MakeBackupPlan({extension,script},adapters,true,true);
  BackupDocument document{Utf8ToWide(unicode),true,{}};
  for (const auto& source : plan.sources())
    document.records.push_back({source,SensitiveBytes(BackupBytes{0,1,255})});
  CheckBackupCoverage(document,plan);
  const auto encoded = EncodeBackupDocument(document);
  // Independent Python struct.pack('<4I', ...) reference, fixed GBRDATA1 bytes.
  const std::string golden =
      "474252444154413101000000010000000a00000004000000e8b584e69699f09f8c9f"
      "010000000100000008000000030000006762726f777365720001ff"
      "020000000100000003000000030000006762660001ff"
      "03000000010000000900000003000000657874656e73696f6e0001ff"
      "040000000100000006000000030000007363726970740001ff";
  std::string actual_hex;
  for (auto byte : encoded.bytes()) { actual_hex += "0123456789abcdef"[byte >> 4]; actual_hex += "0123456789abcdef"[byte & 15]; }
  require(actual_hex == golden);
  const auto decoded = DecodeBackupDocument(encoded);
  require(decoded.name == document.name && decoded.include_login && decoded.records.size() == 4);
  require(EncodeBackupDocument(decoded).bytes() == encoded.bytes());
  CheckBackupCoverage(decoded,RebindBackupPlan(plan,adapters));
  require(BackupDataBudget(document.name,plan) + encoded.bytes().size() == kBackupPayloadLimit + 12);
  require(std::equal(encoded.bytes().begin(),encoded.bytes().begin()+8,"GBRDATA1"));
  require(encoded.bytes()[8] == 1 && encoded.bytes()[12] == 1 && encoded.bytes()[16] == unicode.size() && encoded.bytes()[20] == 4);
  const auto corrupt = [&](size_t offset, uint8_t value) {
    auto bytes = encoded.bytes(); bytes[offset] = value;
    rejects([&] { (void)DecodeBackupDocument(SensitiveBytes(std::move(bytes))); });
  };
  for (size_t offset : {size_t(0),size_t(8),size_t(12),size_t(20)}) corrupt(offset,0xff);
  const auto record = 24 + unicode.size();
  corrupt(record,5); corrupt(record+4,0); corrupt(record+8,0); corrupt(record+12,0xff);
  corrupt(record,3); // An extension cannot replace required browser settings.
  corrupt(record+27,3); // Login mode requires the GBF session declaration.
  corrupt(record+16,'/'); corrupt(24,0xff);
  auto trailing = encoded.bytes(); trailing.push_back(0);
  rejects([&] { (void)DecodeBackupDocument(SensitiveBytes(std::move(trailing))); });
  for (size_t length : {size_t(0),size_t(23),encoded.bytes().size()-1}) {
    BackupBytes bytes(encoded.bytes().begin(),encoded.bytes().begin()+length);
    rejects([&] { (void)DecodeBackupDocument(SensitiveBytes(std::move(bytes))); });
  }
  rejects([&] { (void)MakeBackupPlan({extension,script},adapters,true,false); });
  auto missing = adapters; missing.pop_back();
  rejects([&] { (void)RebindBackupPlan(plan,missing); });
  auto unsupported = adapters; unsupported.back().restore_with_login = false;
  rejects([&] { (void)RebindBackupPlan(plan,unsupported); });
  auto duplicate = adapters; duplicate.push_back(adapters.front());
  rejects([&] { (void)MakeBackupPlan({extension,script},duplicate,true,true); });
  rejects([&] { (void)MakeBackupPlan({extension,extension},adapters,true,true); });
  rejects([&] { (void)MakeBackupPlan({session},adapters,true,true); });
  const auto settings_only = MakeSettingsBackupPlan(adapters);
  require(settings_only.settings_only() && RebindBackupPlan(settings_only,adapters).settings_only());
  rejects([&] { CheckBackupCoverage(document,settings_only); });
  const auto no_login = MakeBackupPlan({extension,script},adapters,false,true);
  unsupported = adapters; unsupported.back().export_without_login = false;
  rejects([&] { (void)RebindBackupPlan(no_login,unsupported); });
  rejects([&] { CheckBackupCoverage(document,no_login); });
  document.include_login = false;
  rejects([&] { (void)EncodeBackupDocument(document); });
  document.include_login = true; document.records.back().source = extension;
  rejects([&] { (void)EncodeBackupDocument(document); });
  document.records.back().source = script; document.records.back().source.schema = 2;
  rejects([&] { CheckBackupCoverage(document,plan); });
  document.records.back().source = script; document.records.back().data = SensitiveBytes(BackupBytes(kBackupPayloadLimit));
  rejects([&] { (void)EncodeBackupDocument(document); });
  BackupDocument without_login{L"plain",false,{}};
  for (const auto& source : no_login.sources()) without_login.records.push_back({source,SensitiveBytes(BackupBytes{})});
  const auto no_login_bytes = EncodeBackupDocument(without_login);
  CheckBackupCoverage(DecodeBackupDocument(no_login_bytes),no_login);
}
}
