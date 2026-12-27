/// @file
/// @brief Lets a signal handler leave `errno` as it found it.

#ifndef TULIA_RUNTIME_CORO_KEPT_ERRNO_HPP
#define TULIA_RUNTIME_CORO_KEPT_ERRNO_HPP

#include "../rt_unwatched.hpp"

#include <cerrno>

namespace tulia::rt {

/// @brief While it lives, `errno` may change; then it is as before.
///
/// `errno` belongs to a thread, and with `--race` each task on it counts as a thread of its own. So
/// ThreadSanitizer would take a handler that runs in one task for a race with another task that has
/// just read `errno`, and must not see this.
class KeptErrno {
public:
  TULIA_RT_UNWATCHED KeptErrno() noexcept : before_(errno) {}

  TULIA_RT_UNWATCHED ~KeptErrno() {
    errno = before_;
  }

  KeptErrno(const KeptErrno&) = delete;
  KeptErrno& operator=(const KeptErrno&) = delete;

private:
  const int before_;
};

} // namespace tulia::rt

#endif // TULIA_RUNTIME_CORO_KEPT_ERRNO_HPP
