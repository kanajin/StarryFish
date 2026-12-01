#include "backup.h"
#include "backup_crypto.h"
#include "backup_envelope_contract.h"
#include "backup_data_contract.h"
#include <array>
#include <iostream>
#include <iterator>
#include <stdexcept>
int main(int argc,char** argv){
  using namespace gbrowser;
  try{
    if(argc==1){
      checks::BackupEnvelopeContract([](bool value){if(!value)throw std::runtime_error("contract failed");});
      size_t check=0;
      checks::BackupDataContract([&](bool value){++check;if(!value)throw std::runtime_error("data contract failed at check "+std::to_string(check));});
      std::array<uint8_t,32> value;value.fill(0xaa);backup_crypto::Erase(value.data(),value.size());
      if(std::any_of(value.begin(),value.end(),[](uint8_t b){return b!=0;}))return 1;
      std::cout<<"PASS shared backup envelope, document, Unicode, coverage and sensitive-buffer contract\n";return 0;
    }
    if(argc!=2 && argc!=3)return 2;
    const std::string mode=argv[1];
    const bool file=mode=="save-file" || mode=="open-file";
    if((file && argc!=3) || (!file && (argc!=2 || (mode!="seal" && mode!="open"))))return 2;
    BackupBytes bytes;char c;while(std::cin.get(c)){if(bytes.size()>=kBackupPayloadLimit+68)return 1;bytes.push_back(static_cast<uint8_t>(c));}
    // Test-only password and stdin/stdout protocol for independent interop.
    SensitiveBytes password(BackupBytes{'s','y','n','t','h','e','t','i','c',0,'p','a','s','s'});
    if(mode=="save-file"){
      SensitiveBytes plaintext(std::move(bytes));SaveBackupFile(argv[2],plaintext,password);
    }else if(mode=="open-file"){
      if(!bytes.empty())return 2;
      const auto result=LoadBackupFile(argv[2],password);std::cout.write(reinterpret_cast<const char*>(result.bytes().data()),result.bytes().size());
    }else if(mode=="seal"){
      SensitiveBytes plaintext(std::move(bytes));const auto result=SealBackup(plaintext,password);
      std::cout.write(reinterpret_cast<const char*>(result.data()),result.size());
    }else{
      const auto result=OpenBackup(bytes,password);std::cout.write(reinterpret_cast<const char*>(result.bytes().data()),result.bytes().size());
    }
    return 0;
  }catch(const std::exception& error){if(argc==1)std::cerr<<error.what()<<'\n';return 1;}
}
