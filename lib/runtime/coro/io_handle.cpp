/// @file
/// @brief Opening for the poller, and waiting without it.

#include "io_handle.hpp"

#include "race_view.hpp"
#include "scheduler.hpp"
#include "system_io.hpp"
#include "worker.hpp"

#include "tulia/runtime/rt_io.h"
#include "tulia/runtime/rt_panic.h"

#include <cstdio>
#include <cstring>

namespace tulia::rt {

IoHandle::IoHandle(int fd, Use use) noexcept : fd_(fd), use_(use) {
  if (use == Use::Own)
    make_non_blocking(fd);
}

std::int64_t IoHandle::try_read(std::span<std::uint8_t> into) const noexcept {
  // Another program may be faster and take it in between. Then this read waits, as it would have
  // without coroutines.
  if (use_ == Use::Shared && !is_ready(fd_, Side::Read))
    return TULIA_IO_NOT_NOW;
  return read_now(fd_, into);
}

IoHandle::~IoHandle() {
  if (Descriptor* const watched = watched_.load()) {
    const Hidden from_race_detector; // all descriptors are in one table
    Scheduler::current()->events().close(*watched);
  }
  close_descriptor(fd_);
}

Descriptor& IoHandle::watched() {
  if (Descriptor* const descriptor = watched_.load())
    return *descriptor;
  const sync::LockScope scope(opening_);
  if (Descriptor* const descriptor = watched_.load())
    return *descriptor;
  int error = 0;
  Descriptor* descriptor = nullptr;
  {
    const Hidden from_race_detector; // all descriptors are in one table
    descriptor = Scheduler::current()->events().open(fd_, error);
  }
  if (descriptor == nullptr) {
    char reason[256];
    std::snprintf(reason, sizeof reason, "the system cannot watch another descriptor: %s",
                  std::strerror(error));
    tulia_rt_panic("RT0003", reason);
  }
  watched_.store(descriptor);
  return *descriptor;
}

void IoHandle::wait_in_thread(Side side) const {
  const BlockingScope makes_up_for_this_worker;
  wait_until_ready(fd_, side);
}

bool IoHandle::wait_until_in_thread(Side side, std::int64_t deadline_ns) const {
  const BlockingScope makes_up_for_this_worker;
  for (;;) {
    const std::int64_t now = sync::now_ns();
    if (deadline_ns <= now)
      return is_ready(fd_, side);
    const std::int64_t remaining_ns = deadline_ns - now;
    const std::int64_t timeout_ms = (remaining_ns + 999'999) / 1'000'000;
    if (wait_until_ready_for(fd_, side, timeout_ms))
      return true;
    if (sync::now_ns() >= deadline_ns)
      return is_ready(fd_, side);
  }
}

} // namespace tulia::rt
