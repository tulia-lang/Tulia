/// @file
/// @brief One end of a pipe, a socket, or the like, as a program has it open.
///
/// It is given to the poller only when a coroutine waits for it the first time. Until then, and in
/// programs without coroutines, it is a descriptor like any other.
#ifndef TULIA_RUNTIME_CORO_IO_HANDLE_HPP
#define TULIA_RUNTIME_CORO_IO_HANDLE_HPP

#include "descriptor.hpp"
#include "sync_layer.hpp"

#include <cstdint>
#include <span>

namespace tulia::rt {

/// @brief An open descriptor that it owns. See the head of this file.
class IoHandle {
public:
  /// @brief Who uses an open file.
  enum class Use : std::uint8_t {
    Own,    ///< Only this program.
    Shared, ///< Others too, who may count on calls that block.
  };

  /// @brief Takes over a descriptor and makes it not block.
  /// @param fd Descriptor of the system.
  /// @param use Whether other programs use the same open file, such as a terminal. Then it stays as
  ///        it is, and try_read() asks first whether there is anything.
  explicit IoHandle(int fd, Use use = Use::Own) noexcept;
  ~IoHandle();
  IoHandle(const IoHandle&) = delete;
  IoHandle& operator=(const IoHandle&) = delete;

  /// @brief The system's number.
  /// @return As given to the constructor.
  [[nodiscard]] int fd() const noexcept {
    return fd_;
  }

  /// @brief How often a side has changed; take it before trying.
  /// @param side Reading or writing.
  /// @return For ReadinessOperation::start().
  [[nodiscard]] std::uint32_t changes(Side side) const noexcept {
    // Before the first wait any number will do: opening makes the poller report what is there
    // already, so at worst there is one try for nothing.
    const Descriptor* const watched = watched_.load();
    return watched == nullptr ? 0 : watched->changes(side);
  }

  /// @brief Reads what is there, without waiting for more.
  /// @param into Where to.
  /// @return Bytes read, 0 at the end, TULIA_IO_NOT_NOW, or the error negated.
  [[nodiscard]] std::int64_t try_read(std::span<std::uint8_t> into) const noexcept;

  /// @brief The descriptor that the poller watches. Stops the program when the system cannot watch
  ///        any more of them.
  /// @return It stays valid until this handle is destroyed.
  [[nodiscard]] Descriptor& watched() TULIA_EXCLUDES(opening_);

  /// @brief Increments the ownership count so two halves can share one descriptor.
  void retain() noexcept {
    refs_.fetch_add(1);
  }

  /// @brief Releases one owner, destroying this handle when the last owner drops.
  void release() noexcept {
    if (refs_.fetch_sub(1) == 1)
      delete this;
  }

  /// @brief Waits on a thread that cannot stop its function.
  /// @param side Reading or writing.
  void wait_in_thread(Side side) const;

  /// @brief Waits on a plain thread until ready or @p deadline_ns elapses.
  /// @param side Reading or writing.
  /// @param deadline_ns Absolute monotonic deadline in nanoseconds.
  /// @return `true` if ready, `false` if the deadline elapsed.
  [[nodiscard]] bool wait_until_in_thread(Side side, std::int64_t deadline_ns) const;

private:
  const int fd_;
  const Use use_;
  sync::Atomic<std::uint32_t> refs_{1};
  sync::Lock opening_;
  sync::Atomic<Descriptor*> watched_{nullptr}; // set once, under the lock
};

} // namespace tulia::rt

#endif // TULIA_RUNTIME_CORO_IO_HANDLE_HPP
