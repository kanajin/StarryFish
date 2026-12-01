#pragma once
#include "cookie_key.h"
#include <Security/Security.h>
#include <sys/types.h>

namespace starryfish::mac::cookie_key {
struct KeychainCalls {
  OSStatus (*set_interaction)(Boolean);
  OSStatus (*get_interaction)(Boolean*);
  OSStatus (*query)(CFDictionaryRef,CFTypeRef*);
};
// Worker-only: disables interaction for its remaining process lifetime.
CookieKeyResult ReadNonInteractive(const KeychainCalls& calls);
bool SignedParent(pid_t parent);
}
