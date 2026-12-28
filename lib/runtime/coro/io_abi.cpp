/// @file
/// @brief The functions of rt_io.h.

#include "coroutine_abi.hpp"
#include "io_handle.hpp"
#include "system_io.hpp"

#include "tulia/runtime/rt_io.h"

#include <array>
#include <cstdint>

namespace {

using namespace tulia::rt;

IoHandle* unwrap(TuliaIo* io) {
  return reinterpret_cast<IoHandle*>(io);
}

TuliaIo* wrap(IoHandle* handle) {
  return reinterpret_cast<TuliaIo*>(handle);
}

} // namespace

// Documented in rt_io.h.
/// @cond
extern "C" {

TuliaIo* tulia_rt_io_adopt(int32_t fd) {
  return wrap(new IoHandle(fd));
}

int32_t tulia_rt_io_share(int32_t fd, TuliaIo** io) {
  const std::int32_t copy = copy_descriptor(fd); // two tasks may wait for the same one
  if (copy < 0)
    return copy;
  *io = wrap(new IoHandle(copy, IoHandle::Use::Shared));
  return 0;
}

int32_t tulia_rt_io_pipe(TuliaIo** read_end, TuliaIo** write_end) {
  std::array<int, 2> ends{};
  if (const std::int32_t error = make_pipe(ends); error != 0)
    return error;
  *read_end = wrap(new IoHandle(ends[0]));
  *write_end = wrap(new IoHandle(ends[1]));
  return 0;
}

void tulia_rt_io_retain(TuliaIo* io) {
  if (io != nullptr)
    unwrap(io)->retain();
}

void tulia_rt_io_close(TuliaIo* io) {
  if (io != nullptr)
    unwrap(io)->release();
}

int64_t tulia_rt_io_try_read(TuliaIo* io, uint8_t* buf, int64_t len, uint32_t* seen) {
  if (len <= 0)
    return 0;
  *seen = unwrap(io)->changes(Side::Read);
  return unwrap(io)->try_read({buf, static_cast<std::size_t>(len)});
}

int64_t tulia_rt_io_try_write(TuliaIo* io, const uint8_t* buf, int64_t len, uint32_t* seen) {
  if (len <= 0)
    return 0;
  *seen = unwrap(io)->changes(Side::Write);
  return write_now(unwrap(io)->fd(), {buf, static_cast<std::size_t>(len)});
}

void tulia_rt_io_wait(TuliaIo* io, int32_t side, uint32_t /*seen*/) {
  unwrap(io)->wait_in_thread(static_cast<Side>(side));
}
TULIA_DEFINE_IN_COROUTINE(tulia_rt_io_wait, ReadinessOperation, Nothing,
                          (TuliaIo * io, int32_t side, uint32_t seen), &unwrap(io)->watched(),
                          static_cast<Side>(side), seen)

int32_t tulia_rt_io_wait_until(TuliaIo* io, int32_t side, uint32_t /*seen*/, int64_t deadline_ns) {
  return unwrap(io)->wait_until_in_thread(static_cast<Side>(side), deadline_ns) ? 1 : 0;
}
TULIA_DEFINE_IN_COROUTINE(tulia_rt_io_wait_until, ReadinessWithinOperation, int32_t,
                          (TuliaIo * io, int32_t side, uint32_t seen, int64_t deadline_ns),
                          &unwrap(io)->watched(), static_cast<Side>(side), seen, deadline_ns)

} // extern "C"
/// @endcond
