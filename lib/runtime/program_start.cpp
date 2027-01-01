/// @file
/// @brief program_start.hpp for systems with POSIX descriptors.

#include "program_start.hpp"

#include "fault_inject.hpp"

#include "tulia/runtime/rt_panic.h"

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <initializer_list>
#include <new>
#include <unistd.h>

namespace tulia::rt {

namespace {

void open_standard_streams() noexcept {
  for (const int stream : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO})
    if (::fcntl(stream, F_GETFD) < 0 && errno == EBADF && !fault::should_fail(fault::Kind::Fd))
      (void)::open("/dev/null", O_RDWR); // gets the lowest free number, which is this one
}

void stop_without_memory() {
  // If showing the message needs memory as well, `new` has to fail instead of coming back here.
  std::set_new_handler(nullptr);
  tulia_rt_panic("RT0003", "out of memory");
}

} // namespace

void prepare_process() noexcept {
  open_standard_streams();
  (void)std::signal(SIGPIPE, SIG_IGN);
#if defined(SIGXFSZ)
  // Hitting RLIMIT_FSIZE should return EFBIG to write() so std/fs reports Err and stdout reports
  // RT0018, rather than killing the process with SIGXFSZ.
  (void)std::signal(SIGXFSZ, SIG_IGN);
#endif
  std::set_new_handler(stop_without_memory);
}

} // namespace tulia::rt
