/// @file
/// @brief Reading from and writing to pipes and sockets without blocking a thread.
///
/// A read consists of trying, waiting for a change, and trying again:
///
///     uint32_t seen;
///     int64_t n;
///     while ((n = tulia_rt_io_try_read(io, buf, len, &seen)) == TULIA_IO_NOT_NOW)
///         tulia_rt_io_wait(io, TULIA_IO_READ, seen);
///
/// `seen` makes sure that a change between the two calls is not missed. After a cancelled wait
/// nothing has been read, and the buffer is not touched any more.
#ifndef TULIA_RUNTIME_RT_IO_H
#define TULIA_RUNTIME_RT_IO_H

#include "tulia/runtime/rt_coro.h"
#include "tulia/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// A pipe's end, a socket, or another descriptor that can be waited for.
typedef struct TuliaIo TuliaIo;

/// Result of a try when there is nothing to read, or no room to write, at the moment.
#define TULIA_IO_NOT_NOW INT64_MIN

/// @name Sides, for tulia_rt_io_wait()
/// @{
#define TULIA_IO_READ 0  ///< To read.
#define TULIA_IO_WRITE 1 ///< To write.
/// @}

/// @brief Takes over a descriptor of the system, and makes it not block.
/// @param fd Descriptor; tulia_rt_io_close() closes it.
/// @return Handle.
TuliaIo* tulia_rt_io_adopt(int32_t fd);
/// @brief Opens a descriptor that other programs use too, such as stdin, and leaves it as it is.
/// @param fd Descriptor, which stays open.
/// @param io Set to a handle for reading; tulia_rt_io_close() frees it.
/// @return 0, or `-errno`.
int32_t tulia_rt_io_share(int32_t fd, TuliaIo** io);
/// @brief Makes a pipe. What is written to one end is read from the other.
/// @param read_end Set to the end to read from.
/// @param write_end Set to the end to write to.
/// @return 0, or `-errno`.
int32_t tulia_rt_io_pipe(TuliaIo** read_end, TuliaIo** write_end);
/// @brief Increments the reference count of @p io so two handles (e.g. reader and writer halves)
///        can share one descriptor. No-op when @p io is null.
/// @param io Handle.
void tulia_rt_io_retain(TuliaIo* io);
/// @brief Releases one reference to @p io, closing the descriptor and freeing the handle when the
///        last reference drops. No-op when @p io is null. Nobody may wait for it when closing.
/// @param io Handle.
void tulia_rt_io_close(TuliaIo* io);
/// @brief Reads what is there.
/// @param io Handle.
/// @param buf Where to.
/// @param len Room in @p buf.
/// @param seen Set to what tulia_rt_io_wait() needs.
/// @return Bytes read, 0 at the end, TULIA_IO_NOT_NOW, or `-errno`.
int64_t tulia_rt_io_try_read(TuliaIo* io, uint8_t* buf, int64_t len, uint32_t* seen)
    TULIA_ACCESS(write_only, 2, 3);
/// @brief Writes as much as there is room for.
/// @param io Handle.
/// @param buf Bytes.
/// @param len How many.
/// @param seen Set to what tulia_rt_io_wait() needs.
/// @return Bytes written, TULIA_IO_NOT_NOW, or `-errno`.
int64_t tulia_rt_io_try_write(TuliaIo* io, const uint8_t* buf, int64_t len, uint32_t* seen)
    TULIA_ACCESS(read_only, 2, 3);
/// @brief Waits until it is worth trying again: a side has changed since the last try.
/// @param io Handle.
/// @param side TULIA_IO_READ or TULIA_IO_WRITE.
/// @param seen What the last try set.
TULIA_WAIT_OPERATION(void, tulia_rt_io_wait, TuliaIo* io, int32_t side, uint32_t seen);
/// @brief Waits until @p side has changed since @p seen or @p deadline_ns (on the monotonic clock
///        of `tulia_rt_os_clock_ns()`) has passed.
/// @param io Handle.
/// @param side TULIA_IO_READ or TULIA_IO_WRITE.
/// @param seen What the last try set.
/// @param deadline_ns Absolute monotonic deadline in nanoseconds.
/// @return `1` if readiness changed, `0` if the deadline elapsed.
TULIA_WAIT_OPERATION(int32_t, tulia_rt_io_wait_until, TuliaIo* io, int32_t side, uint32_t seen,
                     int64_t deadline_ns);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // TULIA_RUNTIME_RT_IO_H
