#pragma once
#include "backup.h"

namespace gbrowser::backup_crypto {
// Existing GBRBAK01 format; adapters must authenticate the entire header.
inline constexpr size_t kHeader=52,kTag=16;
inline constexpr uint32_t kIterations=600000;
void Erase(void* bytes,size_t size) noexcept;
void Random(uint8_t* bytes,uint32_t size);
void Crypt(bool encrypt,const BackupBytes& header,const uint8_t* input,uint32_t length,
           uint8_t* output,uint8_t* tag,const SensitiveBytes& password);
}
