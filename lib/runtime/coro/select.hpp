/// @file
/// @brief `select`: waiting for the first of several sends and receives.
///
/// All arms share one WaitRecord, so exactly one of them ends the wait. While it looks at the
/// channels it holds the locks of all of them, taken in the order of their addresses, so that two
/// `select` on the same channels cannot block each other.
#ifndef TULIA_RUNTIME_CORO_SELECT_HPP
#define TULIA_RUNTIME_CORO_SELECT_HPP

#include "channel.hpp"
#include "timer_heap.hpp"
#include "wait_operation.hpp"
#include "wait_record.hpp"

#include "tulia/runtime/coroutine_layout.h"

#include <cstdint>

namespace tulia::rt {

/// @brief One arm. Compiled code keeps an array of them in its frame and sets `node.value`,
///        `channel` and `is_send`; coroutine_layout.h names their places.
struct alignas(TULIA_SELECT_ARM_ALIGN) SelectArm {
  WaitNode node;                ///< in a list of the channel while the `select` waits
  Channel* channel = nullptr;   ///< where it sends to or receives from
  std::uint32_t is_send = 0;    ///< 0: receives
  std::uint32_t lock_order = 0; ///< at place i: the arm whose channel is locked i-th
};

/// @brief One `select`. See the head of this file.
class SelectOperation : public WaitOperation {
public:
  using WaitOperation::WaitOperation;
  static constexpr WaitKind kKind = WaitKind::Select; ///< for reports

  /// @brief Starts waiting for the first arm.
  /// @param arms Array that lives as long as the operation.
  /// @param count Its length.
  /// @param mode `0` = block, `1` = default (`_`), `2` = duration_ns, `3` = deadline_ns.
  /// @param timeout_ns Nanoseconds for `mode == 2` or `3`; ignored otherwise.
  /// @return Whether the caller has to stop.
  [[nodiscard]] bool start(SelectArm* arms, std::uint32_t count, std::int32_t mode,
                           std::int64_t timeout_ns);

  /// @brief Ends the wait of the other arms. Stops the program when the chosen one sent on a closed
  ///        channel.
  /// @param chosen Number of the arm, or -1 for the default or timeout.
  /// @return False when cancelled.
  [[nodiscard]] bool finish(std::int32_t& chosen);

private:
  void lock_all();
  void unlock_all();
  [[nodiscard]] Channel::Attempt try_arms();

  SelectArm* arms_ = nullptr;
  std::uint32_t count_ = 0;
  bool has_stopped_ = false;
  std::int32_t chosen_ = -1;
  WaitNode timer_;
};

/// @brief Plain-thread implementation of `select`, supporting both blocking and timed modes.
/// @param arms Array of channel arms.
/// @param count Number of channel arms.
/// @param mode `0` = block, `1` = default (`_`), `2` = duration_ns, `3` = deadline_ns.
/// @param timeout_ns Nanoseconds for `mode == 2` or `3`.
/// @return Chosen arm index, or `-1` for default/timeout.
[[nodiscard]] std::int32_t select_in_thread(SelectArm* arms, std::uint32_t count, std::int32_t mode,
                                            std::int64_t timeout_ns);

} // namespace tulia::rt

#endif // TULIA_RUNTIME_CORO_SELECT_HPP
