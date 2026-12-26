#include "product_update.h"
#include <cstdlib>
#include <fcntl.h>
#include <stdexcept>
#include <unistd.h>

namespace {
void Check(bool ok) { if (!ok) throw std::runtime_error("Update exchange check failed"); }
}
int main() {
  using namespace starryfish::mac;
  namespace fs = std::filesystem;
  char path[] = "/private/tmp/sf-update-XXXXXX";
  Check(mkdtemp(path));
  const fs::path root(path);
  const auto old = root/"StarryFish.app", next = root/"Stage"/"StarryFish.app";
  fs::create_directories(old);
  fs::create_directories(next);
  fs::create_directory(old/"old");
  fs::create_directory(next/"new");
  const int first = open(root.c_str(), O_RDONLY|O_DIRECTORY);
  const int second = open(next.parent_path().c_str(), O_RDONLY|O_DIRECTORY);
  const int a = open(old.c_str(), O_RDONLY|O_DIRECTORY);
  const int b = open(next.c_str(), O_RDONLY|O_DIRECTORY);
  Check(!SwapDirectories(first,second,b,a));
  Check(SwapDirectories(first,second,a,b));
  Check(fs::is_directory(old/"new") && fs::is_directory(next/"old"));
  Check(!SwapDirectories(first,second,a,b));
  Check(SwapDirectories(first,second,b,a));
  Check(fs::is_directory(old/"old") && fs::is_directory(next/"new"));
  for (int fd : {first, second, a, b}) close(fd);
  fs::remove_all(root);
}
