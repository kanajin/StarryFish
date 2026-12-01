#include "cookie_keychain.h"
#include <array>
#include <string>
#include <sys/types.h>
#include <unistd.h>

namespace starryfish::mac::cookie_key {
namespace {
template<class T> struct Ref { T value=nullptr; ~Ref() { if (value) CFRelease(value); } };
CookieKeyStatus Status(OSStatus status) {
  if (status==errSecItemNotFound) return CookieKeyStatus::Missing;
  if (status==errSecInteractionNotAllowed || status==errSecAuthFailed || status==errSecUserCanceled) return CookieKeyStatus::AuthorizationRequired;
  return CookieKeyStatus::Unavailable;
}
}
CookieKeyResult ReadNonInteractive(const KeychainCalls& calls) {
  CookieKeyResult result; Boolean allowed=true;
  if (!calls.set_interaction || !calls.get_interaction || !calls.query || calls.set_interaction(false)!=errSecSuccess ||
      calls.get_interaction(&allowed)!=errSecSuccess || allowed) return result;
  const void* keys[]{kSecClass,kSecAttrService,kSecAttrAccount,kSecMatchLimit,kSecReturnData,kSecUseAuthenticationUI};
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  const void* values[]{kSecClassGenericPassword,CFSTR("Chromium Safe Storage"),CFSTR("Chromium"),kSecMatchLimitOne,kCFBooleanTrue,kSecUseAuthenticationUIFail};
#pragma clang diagnostic pop
  Ref<CFDictionaryRef> query{CFDictionaryCreate(nullptr,keys,values,6,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks)};
  if (!query.value) return result;
  Ref<CFTypeRef> found; const auto status=calls.query(query.value,&found.value);
  if (status!=errSecSuccess) { result.status=Status(status); return result; }
  if (!found.value || CFGetTypeID(found.value)!=CFDataGetTypeID()) return result;
  const auto data=static_cast<CFDataRef>(found.value); const auto size=CFDataGetLength(data);
  if (size<1 || size>1024) return result;
  const auto* bytes=CFDataGetBytePtr(data); if (!bytes) return result;
  result.password.emplace(gbrowser::BackupBytes(bytes,bytes+size)); result.status=CookieKeyStatus::Available;
  return result;
}
bool SignedParent(pid_t parent) {
  if (parent<=1 || getppid()!=parent) return false;
  Ref<SecCodeRef> self; Ref<SecStaticCodeRef> static_self; Ref<CFDictionaryRef> info;
  if (SecCodeCopySelf(kSecCSDefaultFlags,&self.value) ||
      SecCodeCopyStaticCode(self.value,kSecCSDefaultFlags,&static_self.value) ||
      SecCodeCopySigningInformation(static_self.value,kSecCSSigningInformation,&info.value)) return false;
  const auto team=CFDictionaryGetValue(info.value,kSecCodeInfoTeamIdentifier);
  if (!team || CFGetTypeID(team)!=CFStringGetTypeID()) return false;
  std::array<char,11> identifier{};
  if (!CFStringGetCString(static_cast<CFStringRef>(team),identifier.data(),identifier.size(),kCFStringEncodingASCII)) return false;
  const std::string value(identifier.data());
  if (value.size()!=10 || value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789")!=value.npos) return false;
  auto requirement=[&](const char* app, Ref<SecRequirementRef>& output) {
    const std::string text=std::string("anchor apple generic and identifier \"")+app+"\" and certificate leaf[subject.OU] = \""+value+"\"";
    Ref<CFStringRef> source{CFStringCreateWithCString(nullptr,text.c_str(),kCFStringEncodingASCII)};
    return source.value && !SecRequirementCreateWithString(source.value,kSecCSDefaultFlags,&output.value);
  };
  Ref<SecRequirementRef> worker_requirement, parent_requirement;
  if (!requirement("org.starryfish.cookie-key",worker_requirement) || !requirement("org.starryfish.browser",parent_requirement) ||
      SecCodeCheckValidity(self.value,kSecCSStrictValidate,worker_requirement.value)) return false;
  Ref<CFNumberRef> pid{CFNumberCreate(nullptr,kCFNumberIntType,&parent)};
  const void* key=kSecGuestAttributePid; const void* pid_value=pid.value;
  Ref<CFDictionaryRef> attributes{CFDictionaryCreate(nullptr,&key,&pid_value,1,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks)};
  Ref<SecCodeRef> caller;
  return pid.value && attributes.value && !SecCodeCopyGuestWithAttributes(nullptr,attributes.value,kSecCSDefaultFlags,&caller.value) &&
      !SecCodeCheckValidity(caller.value,kSecCSStrictValidate,parent_requirement.value) && getppid()==parent;
}
}
