#include "backup_crypto.h"
#include "profile_archive.h"
#include "profile_packet.h"
#include <cstring>
#include <CommonCrypto/CommonKeyDerivation.h>
#include <CommonCrypto/CommonCryptoError.h>
#include <Security/SecRandom.h>
#include <array>
#include <stdexcept>

extern "C" int32_t StarryFishBackupGCM(int32_t encrypt,const uint8_t* key,const uint8_t* header,
    const uint8_t* input,int32_t length,uint8_t* output,uint8_t* tag,int32_t profile);
namespace gbrowser::backup_crypto {
void Erase(void* bytes,size_t size) noexcept {auto cursor=static_cast<volatile uint8_t*>(bytes);while(size--)*cursor++=0;}
void Random(uint8_t* bytes,uint32_t size){
  if(SecRandomCopyBytes(kSecRandomDefault,size,bytes)!=errSecSuccess)throw std::runtime_error("Backup randomness failed");
}
static void Transform(bool encrypt, const uint8_t* header, const uint8_t* input, uint32_t length,
                      uint8_t* output, uint8_t* tag, const SensitiveBytes& password, bool profile) {
  namespace packet = starryfish::packet;
  const auto salt = header + (profile ? packet::kSalt : 24);
  const auto rounds = profile ? packet::kIterations : kIterations;
  struct Key {std::array<uint8_t,32> bytes{};~Key(){Erase(bytes.data(),bytes.size());}} key;
  if(CCKeyDerivationPBKDF(kCCPBKDF2,reinterpret_cast<const char*>(password.bytes().data()),password.bytes().size(),
      salt,16,kCCPRFHmacAlgSHA256,rounds,key.bytes.data(),key.bytes.size())!=kCCSuccess ||
      StarryFishBackupGCM(encrypt?1:0,key.bytes.data(),header,input,static_cast<int32_t>(length),output,tag,profile)!=0)
    throw std::runtime_error("Backup password is incorrect or data could not be authenticated");
}
void Crypt(bool encrypt,const BackupBytes& header,const uint8_t* input,uint32_t length,
           uint8_t* output,uint8_t* tag,const SensitiveBytes& password){
  ValidateBackupPassword(password);
  if(header.size()<kHeader || !input || !output || !tag || !length || length>kBackupPayloadLimit)
    throw std::runtime_error("Backup cryptographic input rejected");
  Transform(encrypt, header.data(), input, length, output, tag, password, false);
}
}

namespace gbrowser {
namespace packet = starryfish::packet;
static void CheckPhrase(const SensitiveBytes& password) {
  const size_t length = password.bytes().size();
  if (length % 2 || !packet::PasswordLength(length / 2)) throw std::runtime_error("Invalid passphrase");
}
BackupBytes SealProfile(const SensitiveBytes& data, const SensitiveBytes& password) {
  CheckPhrase(password);
  if (data.bytes().empty() || data.bytes().size() > packet::kMaximumBytes)
    throw std::runtime_error("Invalid profile length");
  BackupBytes output(packet::kHeader + data.bytes().size());
  std::memcpy(output.data(), packet::kMagic, packet::kSalt);
  backup_crypto::Random(output.data()+packet::kSalt, packet::kTag-packet::kSalt);
  backup_crypto::Transform(true, output.data(), data.bytes().data(), static_cast<uint32_t>(data.bytes().size()),
                           output.data()+packet::kHeader, output.data()+packet::kTag, password, true);
  return output;
}
SensitiveBytes OpenProfilePacket(const BackupBytes& bytes, const SensitiveBytes& password) {
  CheckPhrase(password);
  if (bytes.empty() || !packet::ValidEnvelope({reinterpret_cast<const char*>(bytes.data()), bytes.size()}))
    throw std::runtime_error("Invalid profile archive");
  std::array<uint8_t, 16> tag{};
  std::memcpy(tag.data(), bytes.data()+packet::kTag, tag.size());
  BackupBytes plain(bytes.size()-packet::kHeader);
  try {
    backup_crypto::Transform(false, bytes.data(), bytes.data()+packet::kHeader, static_cast<uint32_t>(plain.size()),
                             plain.data(), tag.data(), password, true);
  } catch (...) { backup_crypto::Erase(plain.data(), plain.size()); throw; }
  return SensitiveBytes(std::move(plain));
}
}
