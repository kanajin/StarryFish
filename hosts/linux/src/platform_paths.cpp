#include "platform_paths.h"
#include "cache_directory.h"
#include <dirent.h>

#include <cerrno>
#include <array>
#include <fcntl.h>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace starryfish::linux_host {
namespace {

class Descriptor {
 public:
  explicit Descriptor(int value) : value_(value) {
    if (value_ < 0) throw std::runtime_error("Cannot open private filesystem entry");
  }
  ~Descriptor() { if (value_ >= 0) close(value_); }
  Descriptor(const Descriptor&) = delete;
  Descriptor& operator=(const Descriptor&) = delete;
  int get() const { return value_; }
  int release() { const int value = value_; value_ = -1; return value; }
  void replace(int value) {
    if (value < 0) throw std::runtime_error("Cannot traverse private directory");
    close(value_);
    value_ = value;
  }

 private:
  int value_;
};

void Require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

bool AbsoluteClean(const std::filesystem::path& path) {
  if (!path.is_absolute() || path.native().find('\0') != std::string::npos) return false;
  for (const auto& part : path) {
    if (part == ".." || part == ".") return false;
  }
  return true;
}

int OpenDirectory(const std::filesystem::path& path, bool create) {
  Require(AbsoluteClean(path), "Private directory must be absolute without dot segments");
  Descriptor current(open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  for (const auto& part : path.relative_path()) {
    if (part.empty()) continue;
    if (create && mkdirat(current.get(), part.c_str(), 0700) < 0 && errno != EEXIST) {
      throw std::runtime_error("Cannot create private directory");
    }
    current.replace(openat(current.get(), part.c_str(),
                           O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  }
  return current.release();
}

void CheckPrivateDirectory(int descriptor) {
  struct stat info {};
  Require(fstat(descriptor, &info) == 0 && S_ISDIR(info.st_mode) &&
              info.st_uid == geteuid() && (info.st_mode & 077) == 0,
          "Private directory ownership or permissions are unsafe");
}

void PrivateDirectory(const std::filesystem::path& path) {
  Descriptor descriptor(OpenDirectory(path, true));
  CheckPrivateDirectory(descriptor.get());
}

void CheckRegularFile(int descriptor) {
  struct stat info {};
  Require(fstat(descriptor, &info) == 0 && S_ISREG(info.st_mode) &&
              info.st_uid == geteuid() && info.st_nlink == 1 &&
              (info.st_mode & 077) == 0,
          "Private file ownership, links or permissions are unsafe");
}

}  // namespace

Paths ResolvePaths(const std::function<std::string(const char*)>& environment) {
  const std::filesystem::path home(environment("HOME"));
  auto resolve = [&](const char* variable, const char* fallback) {
    const std::filesystem::path configured(environment(variable));
    // XDG specifies that relative values are ignored.
    if (configured.is_absolute()) {
      Require(AbsoluteClean(configured), "XDG path contains dot segments");
      return configured;
    }
    Require(AbsoluteClean(home), "An absolute HOME is required for XDG defaults");
    return home / fallback;
  };
  const std::filesystem::path runtime(environment("XDG_RUNTIME_DIR"));
  Require(AbsoluteClean(runtime), "XDG_RUNTIME_DIR must be set by the desktop session");
  return {resolve("XDG_CONFIG_HOME", ".config") / "StarryFish",
          resolve("XDG_DATA_HOME", ".local/share") / "StarryFish",
          resolve("XDG_CACHE_HOME", ".cache") / "StarryFish",
          runtime / "StarryFish"};
}

void PreparePaths(const Paths& paths) {
  Require(geteuid() != 0, "StarryFish must not run as root");
  // The session runtime directory must already exist. Never invent a /tmp fallback.
  Descriptor runtime(OpenDirectory(paths.runtime.parent_path(), false));
  CheckPrivateDirectory(runtime.get());
  for (const auto& path : {paths.config, paths.data, paths.cache, paths.runtime}) {
    PrivateDirectory(path);
  }
  PrivateDirectory(paths.data / "UserData");
}

ProfileLock::ProfileLock(const std::filesystem::path& data) {
  Descriptor directory(OpenDirectory(data, false));
  CheckPrivateDirectory(directory.get());
  Descriptor lock(openat(directory.get(), "profile.lock",
                         O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600));
  CheckRegularFile(lock.get());
  Require(flock(lock.get(), LOCK_EX | LOCK_NB) == 0,
          "This Linux profile is already in use");
  descriptor_ = lock.release();
}

ProfileLock::~ProfileLock() {
  // Do not unlink: all processes must contend for the same inode.
  if (descriptor_ >= 0) close(descriptor_);
}

std::optional<std::string> ReadPrivateFile(const std::filesystem::path& directory,
                                          const std::string& filename, size_t maximum) {
  Require(!filename.empty() && filename != "." && filename != ".." &&
              filename.find('/') == std::string::npos && filename.find('\\') == std::string::npos &&
              filename.find('\0') == std::string::npos && maximum <= 1024 * 1024,
          "Invalid private file read");
  Descriptor parent(OpenDirectory(directory, false));
  CheckPrivateDirectory(parent.get());
  const int fd = openat(parent.get(), filename.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0 && errno == ENOENT) return std::nullopt;
  Descriptor input(fd);
  CheckRegularFile(input.get());
  std::string contents;
  std::array<char, 4096> buffer{};
  while (true) {
    const auto count = read(input.get(), buffer.data(), buffer.size());
    if (count < 0 && errno == EINTR) continue;
    Require(count >= 0, "Cannot read private file");
    if (!count) break;
    Require(contents.size() + static_cast<size_t>(count) <= maximum, "Private file exceeds read limit");
    contents.append(buffer.data(), static_cast<size_t>(count));
  }
  return contents;
}

void AtomicWrite(const std::filesystem::path& directory,
                 const std::string& filename, const std::string& contents) {
  Require(!filename.empty() && filename != "." && filename != ".." &&
              filename.find('/') == std::string::npos &&
              filename.find('\\') == std::string::npos &&
              filename.find('\0') == std::string::npos,
          "Invalid private filename");
  Descriptor parent(OpenDirectory(directory, false));
  CheckPrivateDirectory(parent.get());
  struct stat existing {};
  if (fstatat(parent.get(), filename.c_str(), &existing, AT_SYMLINK_NOFOLLOW) == 0) {
    Require(S_ISREG(existing.st_mode) && existing.st_uid == geteuid() &&
                existing.st_nlink == 1 && (existing.st_mode & 077) == 0,
            "Refusing to replace an unsafe private file");
  } else {
    Require(errno == ENOENT, "Cannot inspect private file");
  }
  // O_EXCL prevents following or replacing any pre-existing temporary entry.
  std::string temporary;
  int fd = -1;
  for (unsigned attempt = 0; attempt < 128; ++attempt) {
    temporary = ".write-" + std::to_string(getpid()) + "-" + std::to_string(attempt);
    fd = openat(parent.get(), temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd >= 0 || errno != EEXIST) break;
  }
  Descriptor output(fd);
  try {
    size_t offset = 0;
    while (offset < contents.size()) {
      const auto count = write(output.get(), contents.data() + offset, contents.size() - offset);
      if (count < 0 && errno == EINTR) continue;
      Require(count > 0, "Cannot write private file");
      offset += static_cast<size_t>(count);
    }
    Require(fsync(output.get()) == 0, "Cannot flush private file");
    Require(renameat(parent.get(), temporary.c_str(), parent.get(), filename.c_str()) == 0,
            "Cannot commit private file");
    Require(fsync(parent.get()) == 0, "Cannot flush private directory");
  } catch (...) {
    unlinkat(parent.get(), temporary.c_str(), 0);
    throw;
  }
}

CacheDirectory::CacheDirectory(const std::filesystem::path& path) : path_(path) {
  Descriptor dir(OpenDirectory(path_, false));
  CheckPrivateDirectory(dir.get());
  fd_ = dir.release();
}
CacheDirectory::~CacheDirectory() { close(fd_); }

namespace {
void CheckLeaf(const std::string& name) {
  Require(!name.empty() && name != "." && name != ".." && name.find('/') == name.npos &&
          name.find('\0') == name.npos, "Invalid cache file name");
}
}
std::shared_ptr<CacheDirectory> CacheDirectory::CreateUnder(const std::filesystem::path& parent,
                                                            const std::string& name) {
  CheckLeaf(name);
  Descriptor dir(OpenDirectory(parent, false));
  CheckPrivateDirectory(dir.get());
  Require(mkdirat(dir.get(), name.c_str(), 0700) == 0 || errno == EEXIST, "Cache directory unavailable");
  auto root = std::make_shared<CacheDirectory>(parent / name);
  struct stat held{}, named{};
  Require(!fstat(root->fd(), &held) && !fstatat(dir.get(), name.c_str(), &named, AT_SYMLINK_NOFOLLOW) &&
          held.st_dev == named.st_dev && held.st_ino == named.st_ino, "Cache directory replaced");
  return root;
}
void CacheDirectory::Verify() const {
  Descriptor current(OpenDirectory(path_, false));
  CheckPrivateDirectory(fd_);
  struct stat held{}, named{};
  Require(!fstat(current.get(), &named) && !fstat(fd_, &held) && named.st_dev == held.st_dev &&
          named.st_ino == held.st_ino, "Cache directory changed");
}
std::vector<std::string> CacheDirectory::Entries() const {
  Verify();
  Descriptor input(openat(fd_, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
  auto* stream = fdopendir(input.get());
  Require(stream != nullptr, "Cannot enumerate cache");
  input.release();
  struct Close { DIR* value; ~Close() { closedir(value); } } close_dir{stream};
  std::vector<std::string> result;
  for (;;) {
    errno = 0;
    auto* entry = readdir(stream);
    if (!entry) { Require(!errno, "Cannot enumerate cache"); break; }
    const std::string name = entry->d_name;
    if (name == "." || name == "..") continue;
    Require(result.size() < 240000, "Cache entry limit");
    result.push_back(name);
  }
  Verify();
  return result;
}
std::optional<std::string> CacheDirectory::Read(const std::string& name) const {
  Verify();
  CheckLeaf(name);
  const int opened = openat(fd_, name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  if (opened < 0 && errno == ENOENT) return std::nullopt;
  Descriptor file(opened);
  CheckRegularFile(file.get());
  std::string bytes;
  std::array<char, 4096> data;
  while (true) {
    const auto count = read(file.get(), data.data(), data.size());
    if (count < 0 && errno == EINTR) continue;
    Require(count >= 0 && bytes.size() + count <= 65536, "Invalid cache marker");
    if (!count) break;
    bytes.append(data.data(), count);
  }
  Verify();
  return bytes;
}
void CacheDirectory::CreateFile(const std::string& name, const std::string& bytes) const {
  Verify();
  CheckLeaf(name);
  Descriptor file(openat(fd_, name.c_str(), O_WRONLY | O_EXCL | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600));
  CheckRegularFile(file.get());
  for (size_t offset = 0; offset < bytes.size();) {
    const auto count = write(file.get(), bytes.data() + offset, bytes.size() - offset);
    if (count < 0 && errno == EINTR) continue;
    Require(count > 0, "Cannot create cache marker");
    offset += count;
  }
  Require(!fsync(file.get()) && !fsync(fd_), "Cannot flush cache marker");
  Verify();
}

}  // namespace starryfish::linux_host
