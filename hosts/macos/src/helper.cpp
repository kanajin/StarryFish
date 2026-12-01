#include "include/cef_app.h"
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <iostream>
#include <string>
#include "include/cef_sandbox_mac.h"
#include "include/wrapper/cef_library_loader.h"
int main(int argc, char** argv) {
  CefScopedSandboxContext sandbox;
  if (!sandbox.Initialize(argc, argv)) return 1;
  for (int i = 1; i < argc; ++i) {
    if (std::string(argv[i]) != "--type=renderer") continue;
    // Synthetic probe only: renderer must not create an arbitrary /tmp file.
    const auto path = "/private/tmp/starryfish-p0-renderer-" + std::to_string(getpid());
    const int fd = open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW, 0600);
    const bool denied = fd < 0 && (errno == EPERM || errno == EACCES);
    if (fd >= 0) { close(fd); unlink(path.c_str()); }
    std::cout << "P0 renderer_file_denied=" << denied << std::endl;
  }
  CefScopedLibraryLoader library;
  if (!library.LoadInHelper()) return 2;
  return CefExecuteProcess(CefMainArgs(argc, argv), nullptr, nullptr);
}
