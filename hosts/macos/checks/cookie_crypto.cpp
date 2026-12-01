#include "cookie_crypto.h"
#include "local_store.h"
#include "mock_cookie_crypto.h"
#include <cerrno>
#include <iostream>
#include <source_location>
#include <sys/wait.h>
#include <unistd.h>

using namespace starryfish::mac;
namespace {
void Check(bool value, const std::source_location where = std::source_location::current()) { if (!value) throw std::runtime_error("synthetic Cookie crypto check failed at " + std::to_string(where.line())); }
gbrowser::SensitiveBytes Data(std::string_view value) { return gbrowser::SensitiveBytes(gbrowser::BackupBytes(value.begin(),value.end())); }
std::string_view View(const gbrowser::SensitiveBytes& value) { return {reinterpret_cast<const char*>(value.bytes().data()),value.bytes().size()}; }
template<class F> void Rejected(F action, const std::source_location where = std::source_location::current()) { bool rejected = false; try { action(); } catch (const StorageFailure&) { rejected = true; } Check(rejected,where); }
}
int main() { try {
  Rejected([] { CookieCryptor crypt(Data("")); });
  Rejected([] { CookieCryptor crypt(Data(std::string(1025,'x'))); });
  CookieCryptor crypt(Data("mock_password")), other(Data("different synthetic password"));
  for (size_t length : {32u,33u,47u,48u,63u,64u,1024u}) {
    std::string plain(length,'x'); plain[31] = '\0'; if (length > 32) plain[32] = '\xff';
    // Independent known derived key from Chromium's published answer test.
    auto expected = fixture::MockCookieEncrypt(plain), cipher = crypt.Encrypt(plain);
    Check(cipher.bytes() == expected.bytes() && crypt.Decrypt(View(expected)).bytes() == Data(plain).bytes());
    Check(other.Encrypt(plain).bytes() != cipher.bytes());
  }
  const auto empty_value = std::string(32,'x'); auto valid = crypt.Encrypt(empty_value);
  for (const auto desired : {0u,17u,128u,144u}) {
    auto bad_padding = valid.bytes(); bad_padding[34] ^= 16 ^ desired;
    Rejected([&] { crypt.Decrypt({reinterpret_cast<const char*>(bad_padding.data()),bad_padding.size()}); });
  }
  auto inconsistent = valid.bytes(); inconsistent[33] ^= 1;
  Rejected([&] { crypt.Decrypt({reinterpret_cast<const char*>(inconsistent.data()),inconsistent.size()}); });
  for (const auto& bad : {std::string(),std::string("v10"),std::string(50,'x'),std::string("v11")+std::string(48,'x'),std::string("v20")+std::string(48,'x')})
    Rejected([&] { crypt.Decrypt(bad); });
  for (size_t length : {0u,31u}) {
    const auto plain = std::string(length,'x'); Rejected([&] { crypt.Encrypt(plain); });
    auto short_plain = fixture::MockCookieEncrypt(plain); Rejected([&] { crypt.Decrypt(View(short_plain)); });
  }
  const auto excessive = std::string(gbrowser::kBackupPayloadLimit+1,'x');
  Rejected([&] { crypt.Encrypt(excessive); }); Rejected([&] { crypt.Decrypt(excessive); });
  Rejected([&] { crypt.Encrypt(std::string(gbrowser::kBackupPayloadLimit-16,'x')); });
  const auto bounded = std::string(gbrowser::kBackupPayloadLimit-17,'x'); auto largest = crypt.Encrypt(bounded);
  Check(largest.bytes().size() == gbrowser::kBackupPayloadLimit-13 && crypt.Decrypt(View(largest)).bytes() == Data(bounded).bytes());
  // Binary password bytes must not be truncated at NUL.
  CookieCryptor binary(Data(std::string_view("a\0b",3))), truncated(Data("a"));
  auto cipher = binary.Encrypt(empty_value);
  Check(cipher.bytes() != truncated.Encrypt(empty_value).bytes() && binary.Decrypt(View(cipher)).bytes() == Data(empty_value).bytes());
  const auto pid = fork(); Check(pid >= 0);
  if (!pid) { try { Rejected([&] { crypt.Encrypt(empty_value); }); Rejected([&] { crypt.Decrypt(View(valid)); }); _exit(0); } catch (...) { _exit(1); } }
  int status = 0; pid_t waited; do { waited=waitpid(pid,&status,0); } while (waited < 0 && errno == EINTR);
  Check(waited == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
  std::cout << "PASS fixed Chromium v10 password derivation, known key, binary bytes, padding, bounds and PID guard; no Keychain access\n";
  return 0;
} catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; } }
