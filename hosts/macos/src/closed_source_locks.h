#pragma once
#include <mutex>
#include <set>
#include <utility>
#include <sys/types.h>

namespace starryfish::mac::closed_source {
// Every source opener shares this registry: even a failed open followed by a
// close can release another reader's process-wide POSIX lock on that inode.
struct Locks {
  std::mutex mutex;
  std::set<std::pair<dev_t, ino_t>> held;
};
inline Locks& All() { static Locks locks; return locks; }
}
