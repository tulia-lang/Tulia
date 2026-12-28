/// @file
/// @brief What the runtime asks of the system for a descriptor, except watching it.
///
/// Purpose: another system needs an implementation of this file and of poller.hpp, and nothing else
/// of the runtime's input and output changes. posix_io.cpp is the one for Linux, macOS and the
/// BSDs. Errors are the system's numbers; tulia_rt_os_error_kind() gives them a meaning that is the
/// same everywhere.
#ifndef TULIA_RUNTIME_CORO_SYSTEM_IO_HPP
#define TULIA_RUNTIME_CORO_SYSTEM_IO_HPP

#include <array>
#include <cstdint>
#include <span>

namespace tulia::rt {

enum class Side : std::uint8_t;

/// @name None of these waits, except wait_until_ready()
/// @{

/// @brief Makes a descriptor give up instead of blocking its thread.
/// @param fd Descriptor.
void make_non_blocking(int fd) noexcept;
/// @brief Closes a descriptor. It is gone even if the system reports an error.
/// @param fd Descriptor.
void close_descriptor(int fd) noexcept;
/// @brief Makes a pipe whose ends do not block, and are not given to other programs.
/// @param ends Set to the end to read from and the end to write to.
/// @return 0, or the error negated.
[[nodiscard]] std::int32_t make_pipe(std::array<int, 2>& ends) noexcept;
/// @brief Reads what is there.
/// @param fd Descriptor that does not block.
/// @param into Where to; not empty.
/// @return Bytes read, 0 at the end, TULIA_IO_NOT_NOW, or the error negated.
[[nodiscard]] std::int64_t read_now(int fd, std::span<std::uint8_t> into) noexcept;
/// @brief Writes as much as there is room for.
/// @param fd Descriptor that does not block.
/// @param from Bytes; not empty.
/// @return Bytes written, TULIA_IO_NOT_NOW, or the error negated.
[[nodiscard]] std::int64_t write_now(int fd, std::span<const std::uint8_t> from) noexcept;
/// @brief Gives an open file another descriptor, above those of the standard streams, which is not
///        given to other programs.
/// @param fd Descriptor.
/// @return The new one, or the error negated.
[[nodiscard]] std::int32_t copy_descriptor(int fd) noexcept;
/// @brief Asks whether reading or writing would find something to do.
/// @param fd Descriptor, which may be one that blocks.
/// @param side Reading or writing.
/// @return True also when it has ended or failed.
[[nodiscard]] bool is_ready(int fd, Side side) noexcept;
/// @brief Blocks the thread until a descriptor is ready, has ended, or has failed.
/// @param fd Descriptor.
/// @param side What to be ready for.
void wait_until_ready(int fd, Side side) noexcept;
/// @brief Blocks the thread until a descriptor is ready or @p timeout_ms elapses.
/// @param fd Descriptor.
/// @param side What to be ready for.
/// @param timeout_ms Maximum wait in milliseconds (`<= 0` polls without blocking).
/// @return `true` if ready/ended/failed, `false` if the timeout elapsed.
[[nodiscard]] bool wait_until_ready_for(int fd, Side side, std::int64_t timeout_ms) noexcept;
/// @}

} // namespace tulia::rt

#endif // TULIA_RUNTIME_CORO_SYSTEM_IO_HPP
