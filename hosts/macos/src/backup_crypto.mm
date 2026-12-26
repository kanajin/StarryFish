#include "backup_crypto.h"
#include <CommonCrypto/CommonKeyDerivation.h>
#include <CommonCrypto/CommonCryptoError.h>
#include <Security/SecRandom.h>
#include <array>
#include <stdexcept>

extern "C" int32_t StarryFishBackupGCM(int32_t encrypt,const uint8_t* key,const uint8_t* header,
    const uint8_t* input,int32_t length,uint8_t* output,uint8_t* tag);
namespace gbrowser::backup_crypto {
void Erase(void* bytes,size_t size) noexcept {auto cursor=static_cast<volatile uint8_t*>(bytes);while(size--)*cursor++=0;}
void Random(uint8_t* bytes,uint32_t size){
  if(SecRandomCopyBytes(kSecRandomDefault,size,bytes)!=errSecSuccess)throw std::runtime_error("Backup randomness failed");
}
void Crypt(bool encrypt,const BackupBytes& header,const uint8_t* input,uint32_t length,
           uint8_t* output,uint8_t* tag,const SensitiveBytes& password){
  ValidateBackupPassword(password);
  if(header.size()<kHeader || !input || !output || !tag || !length || length>kBackupPayloadLimit)throw std::runtime_error("Backup cryptographic input rejected");
  struct Key {std::array<uint8_t,32> bytes{};~Key(){Erase(bytes.data(),bytes.size());}} key;
  if(CCKeyDerivationPBKDF(kCCPBKDF2,reinterpret_cast<const char*>(password.bytes().data()),password.bytes().size(),
      header.data()+24,16,kCCPRFHmacAlgSHA256,kIterations,key.bytes.data(),key.bytes.size())!=kCCSuccess ||
      StarryFishBackupGCM(encrypt?1:0,key.bytes.data(),header.data(),input,static_cast<int32_t>(length),output,tag)!=0)
    throw std::runtime_error("Backup password is incorrect or data could not be authenticated");
}
}
