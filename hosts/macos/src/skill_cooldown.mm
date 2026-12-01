#import <Foundation/Foundation.h>
#include "skill_cooldown.h"
namespace starryfish::mac {
namespace {
struct Node {
  id value = nil;
  bool IsObject() const { return [value isKindOfClass:[NSDictionary class]]; }
  bool IsArray() const { return [value isKindOfClass:[NSArray class]]; }
  bool IsString() const { return [value isKindOfClass:[NSString class]]; }
  bool IsNumber() const {
    return [value isKindOfClass:[NSNumber class]] && CFGetTypeID((__bridge CFTypeRef)value) != CFBooleanGetTypeID();
  }
  double Number() const { return [value doubleValue]; }
  std::string String() const {
    NSData* bytes = [value dataUsingEncoding:NSUTF8StringEncoding];
    return bytes ? std::string(static_cast<const char*>(bytes.bytes), bytes.length) : std::string{};
  }
  bool Has(const char* key) const { return IsObject() && [value objectForKey:[NSString stringWithUTF8String:key]] != nil; }
  Node Get(const char* key) const { return {IsObject() ? [value objectForKey:[NSString stringWithUTF8String:key]] : nil}; }
  Node At(size_t index) const { return {IsArray() && index < Size() ? [value objectAtIndex:index] : nil}; }
  size_t Size() const { return IsObject() || IsArray() ? [value count] : 0; }
  template <class F> void Each(F visit) const { for (id key in value) visit(Node{[value objectForKey:key]}); }
};
}
std::optional<gbrowser::cooldown::Snapshot> ParseCooldown(const std::string& body) {
  if (body.size() > 1024 * 1024) return std::nullopt;
  @autoreleasepool {
    NSData* data = [NSData dataWithBytes:body.data() length:body.size()];
    id root = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
    return gbrowser::cooldown::ParseValue(Node{root});
  }
}
}
