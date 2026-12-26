#include "cookie_key_wire.h"
#include "cookie_keychain.h"

int main(int argc, char**) {
  if (argc!=1) return 2;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  return starryfish::mac::cookie_key::RunWorker(starryfish::mac::cookie_key::SignedParent,[] {
    return starryfish::mac::cookie_key::ReadNonInteractive({SecKeychainSetUserInteractionAllowed,SecKeychainGetUserInteractionAllowed,SecItemCopyMatching});
  });
#pragma clang diagnostic pop
}
