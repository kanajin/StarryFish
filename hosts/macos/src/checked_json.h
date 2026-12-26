#pragma once
#import <Foundation/Foundation.h>
#include <string>
#include <vector>

namespace starryfish::mac {
// Strict UTF-8, duplicate decoded keys, depth/node and byte limits before
// Foundation materializes values. Result has autorelease-pool lifetime.
id CheckedJson(const std::string& bytes,size_t limit);
// Offsets into a fully checked top-level object. Values retain their original
// JSON tokens (including number spelling); no decoded plaintext is retained.
struct JsonMemberSpan { size_t key_begin, key_end, value_begin, value_end; };
std::vector<JsonMemberSpan> CheckedJsonObjectMembers(const std::string& bytes,size_t limit);
}
