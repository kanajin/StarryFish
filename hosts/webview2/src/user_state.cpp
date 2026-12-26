#include "user_state.h"
#include "browser_policy.h"
#include "core.h"
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace gbrowser::webview {
namespace {
void Require(bool value) { if (!value) throw std::runtime_error("Gbrowser设置文件异常，原文件及暂存证据保留"); }
struct File { HANDLE value; ~File() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); } };
void Regular(HANDLE file) {
  BY_HANDLE_FILE_INFORMATION info{};
  Require(GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, &info) &&
      !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) && info.nNumberOfLinks == 1);
}
std::optional<std::string> Read(const std::filesystem::path& path) {
  RequireSafePath(path);
  File file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr)};
  if (file.value == INVALID_HANDLE_VALUE) {
    if (GetLastError() == ERROR_FILE_NOT_FOUND) return {};
    throw std::runtime_error("无法读取Gbrowser设置，请保留文件并停止该操作");
  }
  Regular(file.value); LARGE_INTEGER size{};
  Require(GetFileSizeEx(file.value, &size) && size.QuadPart > 0 && size.QuadPart <= 65536);
  std::string bytes(static_cast<size_t>(size.QuadPart), '\0'); DWORD read = 0;
  Require(ReadFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) && read == bytes.size());
  return bytes;
}
}
UserStateFile::UserStateFile(std::filesystem::path path) : path_(std::move(path)), bytes_(Read(path_)) {}
void UserStateFile::Save(const std::string& bytes) {
  Require(!bytes.empty() && bytes.size() <= 65536);
  Require(Read(path_) == bytes_);
  if (bytes_ && *bytes_ == bytes) return;
  std::array<unsigned char, 16> random{};
  Require(BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0);
  std::wstring name = L"gbrowser-state-"; constexpr wchar_t hex[] = L"0123456789abcdef";
  for (auto byte : random) { name += hex[byte >> 4]; name += hex[byte & 15]; }
  const auto pending = path_.parent_path() / (name + L".pending"); RequireSafePath(pending);
  File file{CreateFileW(pending.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
      FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
  Require(file.value != INVALID_HANDLE_VALUE); Regular(file.value); DWORD written = 0;
  Require(WriteFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
      written == bytes.size() && FlushFileBuffers(file.value));
  RequireSafePath(path_); Require(Read(path_) == bytes_);
  const auto destination = path_.native(); Require(destination.size() < 32767);
  const auto size = sizeof(FILE_RENAME_INFO) + (destination.size() + 1) * sizeof(wchar_t);
  auto memory = std::make_unique<unsigned char[]>(size);
  auto* rename = new (memory.get()) FILE_RENAME_INFO{};
  rename->ReplaceIfExists = TRUE;
  rename->FileNameLength = static_cast<DWORD>(destination.size() * sizeof(wchar_t));
  memcpy(rename->FileName, destination.c_str(), (destination.size() + 1) * sizeof(wchar_t));
  Require(SetFileInformationByHandle(file.value, FileRenameInfo, rename, static_cast<DWORD>(size)));
  // The publication handle still excludes other readers. Release it before
  // readback, which also distinguishes a completed save from an unknown result.
  Require(CloseHandle(file.value) != FALSE); file.value = INVALID_HANDLE_VALUE;
  Require(Read(path_) == std::optional<std::string>(bytes));
  bytes_ = bytes;
}
}
