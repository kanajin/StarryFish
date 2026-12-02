#include "browser_update.h"
#include "core.h"
#include "directory_pin.h"
#include "file_digest.h"
#include <bcrypt.h>
#include <wincrypt.h>
#include <algorithm>
#include <array>
#include <memory>
#include <stdexcept>

namespace gbrowser::webview {
namespace {
void Require(bool ok) { if (!ok) throw std::runtime_error("无法核对已登记的 StarryFish 更新程序"); }
constexpr wchar_t kRegistration[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\StarryFish";

std::string RegisteredIdentity(const std::filesystem::path& root) {
  std::array<wchar_t, MAX_PATH + 1> location{};
  DWORD size = sizeof(location);
  Require(RegGetValueW(HKEY_CURRENT_USER, kRegistration, L"InstallLocation", RRF_RT_REG_SZ,
      nullptr, location.data(), &size) == ERROR_SUCCESS && _wcsicmp(root.c_str(), location.data()) == 0);
  BYTE bytes[4096]{};
  size = sizeof(bytes);
  Require(RegGetValueW(HKEY_CURRENT_USER, kRegistration, L"BrowserUpdateIdentity", RRF_RT_REG_BINARY,
      nullptr, bytes, &size) == ERROR_SUCCESS);
  return DecodeBrowserUpdateIdentity(root, bytes, size);
}

winrt::handle PinSetup(const std::filesystem::path& path, const std::string& expected) {
  const auto file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  Require(file != INVALID_HANDLE_VALUE);
  winrt::handle pinned{file};
  BY_HANDLE_FILE_INFORMATION info{};
  Require(GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, &info) &&
      !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
      info.nNumberOfLinks == 1 && !info.nFileSizeHigh && info.nFileSizeLow && info.nFileSizeLow <= 64 * 1024 * 1024);
  FileDigest digest;
  std::array<BYTE, 65536> buffer;
  DWORD count = 0;
  do {
    Require(ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr) != FALSE);
    if (count) digest.Add(buffer.data(), count);
  } while (count);
  Require(digest.Finish() == expected);
  return pinned;
}

winrt::handle NewEvent(const std::wstring& name) {
  winrt::handle event{CreateEventW(nullptr, TRUE, FALSE, name.c_str())};
  Require(event && GetLastError() != ERROR_ALREADY_EXISTS);
  return event;
}
std::wstring LowerRoot(const std::filesystem::path& root) {
  const auto& path = root.native();
  auto count = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, path.c_str(), -1, nullptr, 0, nullptr, nullptr, 0);
  Require(count > 1);
  std::wstring lower(static_cast<size_t>(count), L'\0');
  Require(LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, path.c_str(), -1, lower.data(), count,
      nullptr, nullptr, 0) == count);
  lower.pop_back();
  return lower;
}
}

std::string DecodeBrowserUpdateIdentity(const std::filesystem::path& root, BYTE* bytes, DWORD size) {
  auto entropy = "StarryFish.BrowserUpdate.v1\n" + WideToUtf8(LowerRoot(root));
  DATA_BLOB input{size, bytes}, extra{static_cast<DWORD>(entropy.size()), reinterpret_cast<BYTE*>(entropy.data())}, plain{};
  Require(CryptUnprotectData(&input, nullptr, &extra, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain) != FALSE);
  std::unique_ptr<BYTE, decltype(&LocalFree)> held(plain.pbData, LocalFree);
  Require(plain.cbData == 64);
  std::string digest(reinterpret_cast<char*>(plain.pbData), plain.cbData);
  Require(std::all_of(digest.begin(), digest.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  }));
  return digest;
}

void BrowserUpdateProcess::Start(const std::filesystem::path& root,
    const std::filesystem::path& installation_state, bool tarou) {
  const auto digest = RegisteredIdentity(root);
  const auto lower = LowerRoot(root);
  FileDigest root_id;
  root_id.Add(lower.data(), lower.size() * sizeof(wchar_t));
  const auto folder = installation_state.parent_path().parent_path() / L"SetupCache" /
      Utf8ToWide(root_id.Finish().substr(0, 16)) / Utf8ToWide(digest.substr(0, 16));
  DirectoryPins directories;
  const auto setup = directories.Tree(folder) / L"StarryFishSetup.exe";
  auto pinned = PinSetup(setup, digest); // Keep image and ancestors stable through CreateProcess.
  std::array<BYTE, 16> random{};
  Require(BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0);
  constexpr wchar_t hex[] = L"0123456789abcdef";
  std::wstring nonce;
  for (auto byte : random) { nonce += hex[byte >> 4]; nonce += hex[byte & 15]; }
  const auto event = L"Local\\StarryFish.Update." + nonce;
  ready_ = NewEvent(event);
  accepted_ = NewEvent(event + L".accepted");
  cancelled_ = NewEvent(event + L".cancel");
  auto args = L"\"" + setup.native() + L"\" --browser-update " + (tarou ? L"tarou " : L"application ") +
      std::to_wstring(GetCurrentProcessId()) + L" " + nonce;
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION child{};
  Require(CreateProcessW(setup.c_str(), args.data(), nullptr, nullptr, FALSE, 0, nullptr,
      folder.c_str(), &startup, &child) != FALSE);
  CloseHandle(child.hThread);
  process_.attach(child.hProcess);
  tarou_ = tarou;
}

std::optional<DWORD> BrowserUpdateProcess::ExitCode() const {
  if (WaitForSingleObject(process_.get(), 0) == WAIT_TIMEOUT) return {};
  DWORD code = 1;
  GetExitCodeProcess(process_.get(), &code);
  return code;
}
bool BrowserUpdateProcess::Ready() const { return WaitForSingleObject(ready_.get(), 0) == WAIT_OBJECT_0; }
bool BrowserUpdateProcess::AcceptClose() const { return SetEvent(accepted_.get()) != FALSE; }
void BrowserUpdateProcess::Cancel() const { SetEvent(cancelled_.get()); }
}
