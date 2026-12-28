/// @file
/// @brief Locking several channels, trying the arms, and waiting for the first.

#include "select.hpp"

#include "sleep.hpp"
#include "worker.hpp"

#include "tulia/runtime/coroutine_layout.h"

#include <cstddef>
#include <functional>

namespace tulia::rt {

using sync::LockScope;

/// For the places in coroutine_layout.h.
constexpr std::size_t kPointerBytes = sizeof(void*);

static_assert(offsetof(SelectArm, node) + offsetof(WaitNode, value) ==
              TULIA_SELECT_ARM_VALUE(kPointerBytes));
static_assert(offsetof(SelectArm, node) + offsetof(WaitNode, succeeded) ==
              TULIA_SELECT_ARM_SUCCEEDED(kPointerBytes));
static_assert(offsetof(SelectArm, channel) == TULIA_SELECT_ARM_CHANNEL(kPointerBytes));
static_assert(offsetof(SelectArm, is_send) == TULIA_SELECT_ARM_IS_SEND(kPointerBytes));
static_assert(sizeof(SelectArm) == TULIA_SELECT_ARM_BYTES(kPointerBytes));

namespace {

/// @brief Fills in SelectArm::lock_order by insertion: a `select` has few arms.
void sort_by_channel(SelectArm* arms, std::uint32_t count) {
  for (std::uint32_t i = 0; i < count; ++i) {
    std::uint32_t place = i;
    while (place > 0 && std::less<>{}(arms[i].channel, arms[arms[place - 1].lock_order].channel)) {
      arms[place].lock_order = arms[place - 1].lock_order;
      --place;
    }
    arms[place].lock_order = i;
  }
}

/// @brief A number that differs from call to call, so that no arm is preferred.
std::uint64_t any_number() {
  if (Worker* const worker = Worker::current())
    return worker->random();
  static sync::Atomic<std::uint64_t> next{0};
  return next.fetch_add(1, std::memory_order_relaxed);
}

/// @brief Acquires every distinct channel lock in sorted `lock_order`.
/// @param arms Array of select arms.
/// @param count Number of elements in @p arms.
void lock_arms(SelectArm* arms, std::uint32_t count) TULIA_UNCHECKED_LOCKING {
  const Channel* before = nullptr;
  for (std::uint32_t i = 0; i < count; ++i) {
    Channel* const ch = arms[arms[i].lock_order].channel;
    if (ch != before)
      ch->lock().acquire();
    before = ch;
  }
}

/// @brief Releases every distinct channel lock in sorted `lock_order`.
/// @param arms Array of select arms.
/// @param count Number of elements in @p arms.
void unlock_arms(SelectArm* arms, std::uint32_t count) TULIA_UNCHECKED_LOCKING {
  const Channel* before = nullptr;
  for (std::uint32_t i = 0; i < count; ++i) {
    Channel* const ch = arms[arms[i].lock_order].channel;
    if (ch != before)
      ch->lock().release();
    before = ch;
  }
}

} // namespace

// The checker cannot follow a number of locks that is known at run time only.
void SelectOperation::lock_all() TULIA_UNCHECKED_LOCKING {
  const Channel* before = nullptr;
  for (std::uint32_t i = 0; i < count_; ++i) {
    Channel* const channel = arms_[arms_[i].lock_order].channel;
    if (channel != before)
      channel->lock().acquire();
    before = channel;
  }
}

void SelectOperation::unlock_all() TULIA_UNCHECKED_LOCKING {
  const Channel* before = nullptr;
  for (std::uint32_t i = 0; i < count_; ++i) {
    Channel* const channel = arms_[arms_[i].lock_order].channel;
    if (channel != before)
      channel->lock().release();
    before = channel;
  }
}

Channel::Attempt SelectOperation::try_arms() TULIA_UNCHECKED_LOCKING {
  const std::uint64_t first = count_ > 1 ? any_number() : 0;
  for (std::uint32_t i = 0; i < count_; ++i) {
    const auto number = static_cast<std::uint32_t>((first + i) % count_);
    SelectArm& arm = arms_[number];
    const Channel::Attempt attempt =
        arm.is_send != 0 ? arm.channel->try_send(arm.node) : arm.channel->try_receive(arm.node);
    if (attempt.is_done) {
      chosen_ = static_cast<std::int32_t>(number);
      return attempt;
    }
  }
  return {};
}

#if !defined(TULIA_RT_SIMULATED)
static_assert(sizeof(SelectOperation) <= TULIA_WAIT_OPERATION_BYTES);
#endif

bool SelectOperation::start(SelectArm* arms, std::uint32_t count, std::int32_t mode,
                            std::int64_t timeout_ns) TULIA_UNCHECKED_LOCKING {
  if (was_cancelled_before())
    return false;

  arms_ = arms;
  count_ = count;
  for (std::uint32_t i = 0; i < count; ++i) {
    WaitNode node;
    node.record = &record_;
    node.value = arms[i].node.value; // the caller has set only this
    node.index = i;
    arms[i].node = node;
  }

  sort_by_channel(arms, count);
  lock_all();
  const Channel::Attempt attempt = try_arms();
  if (attempt.is_done || mode == 1) {
    unlock_all();
    if (attempt.to_wake != nullptr)
      attempt.to_wake->record->wake();
    return false;
  }
  const std::int64_t deadline =
      mode == 2 ? deadline_after(timeout_ns) : (mode == 3 ? timeout_ns : 0);
  if ((mode == 2 && timeout_ns <= 0) || (mode == 3 && timeout_ns <= sync::now_ns())) {
    unlock_all();
    return false;
  }

  for (std::uint32_t i = 0; i < count; ++i) {
    if (arms[i].is_send != 0)
      arms[i].channel->link_sender(arms[i].node);
    else
      arms[i].channel->link_receiver(arms[i].node);
  }
  has_stopped_ = true;
  unlock_all();
  if (mode == 2 || mode == 3) {
    timer_.record = &record_;
    timer_.index = count;
    timer_.deadline_ns = deadline;
    start_timer(timer_);
  }
  return stop_until_woken();
}

bool SelectOperation::finish(std::int32_t& chosen) {
  if (has_stopped_) {
    for (std::uint32_t i = 0; i < count_; ++i) {
      SelectArm& arm = arms_[i];
      const LockScope scope(arm.channel->lock());
      if (arm.is_send != 0)
        arm.channel->unlink_sender(arm.node);
      else
        arm.channel->unlink_receiver(arm.node);
    }
    if (timer_.record != nullptr)
      stop_timer(timer_);
    if (!was_cancelled()) {
      const std::uint32_t winner = record_.winner();
      chosen_ = winner == count_ ? -1 : static_cast<std::int32_t>(winner);
    }
  }
  chosen = chosen_;
  if (!was_cancelled() && chosen_ >= 0) {
    const SelectArm& arm = arms_[chosen_];
    if (arm.is_send != 0 && !arm.node.succeeded)
      fail_send_on_closed_channel();
  }
  return end();
}

std::int32_t select_in_thread(SelectArm* arms, std::uint32_t count, std::int32_t mode,
                              std::int64_t timeout_ns) TULIA_UNCHECKED_LOCKING {
  if (mode == 0 || mode == 1)
    return run_in_thread<SelectOperation, std::int32_t>(arms, count, mode, timeout_ns);
  sync::Signal signal;
  WaitRecord record(signal);
  for (std::uint32_t i = 0; i < count; ++i) {
    WaitNode node;
    node.record = &record;
    node.value = arms[i].node.value;
    node.index = i;
    arms[i].node = node;
  }
  sort_by_channel(arms, count);
  lock_arms(arms, count);
  const std::uint64_t first = count > 1 ? any_number() : 0;
  for (std::uint32_t i = 0; i < count; ++i) {
    const auto idx = static_cast<std::uint32_t>((first + i) % count);
    SelectArm& arm = arms[idx];
    const Channel::Attempt attempt =
        arm.is_send != 0 ? arm.channel->try_send(arm.node) : arm.channel->try_receive(arm.node);
    if (attempt.is_done) {
      unlock_arms(arms, count);
      if (attempt.to_wake != nullptr)
        attempt.to_wake->record->wake();
      if (arm.is_send != 0 && !arm.node.succeeded)
        fail_send_on_closed_channel();
      return static_cast<std::int32_t>(idx);
    }
  }
  const std::int64_t deadline = mode == 2 ? deadline_after(timeout_ns) : timeout_ns;
  if ((mode == 2 && timeout_ns <= 0) || (mode == 3 && timeout_ns <= sync::now_ns())) {
    unlock_arms(arms, count);
    return -1;
  }
  for (std::uint32_t i = 0; i < count; ++i) {
    if (arms[i].is_send != 0)
      arms[i].channel->link_sender(arms[i].node);
    else
      arms[i].channel->link_receiver(arms[i].node);
  }
  unlock_arms(arms, count);

  bool woken = false;
  {
    const BlockingScope makes_up_for_this_worker;
    woken = signal.sleep_until(deadline);
  }
  if (!woken && !record.try_claim(count))
    signal.sleep();
  for (std::uint32_t i = 0; i < count; ++i) {
    const LockScope scope(arms[i].channel->lock());
    if (arms[i].is_send != 0)
      arms[i].channel->unlink_sender(arms[i].node);
    else
      arms[i].channel->unlink_receiver(arms[i].node);
  }
  const std::uint32_t winner = record.winner();
  if (winner == count)
    return -1;
  if (arms[winner].is_send != 0 && !arms[winner].node.succeeded)
    fail_send_on_closed_channel();
  return static_cast<std::int32_t>(winner);
}

/// @brief Acquires every distinct channel lock in sorted `lock_order`.
/// @param arms Array of select arms.
/// @param count Number of elements in @p arms.
void lock_arms(SelectArm* arms, std::uint32_t count) TULIA_UNCHECKED_LOCKING {
  const Channel* before = nullptr;
  for (std::uint32_t i = 0; i < count; ++i) {
    Channel* const ch = arms[arms[i].lock_order].channel;
    if (ch != before)
      ch->lock().acquire();
    before = ch;
  }
}

/// @brief Releases every distinct channel lock in sorted `lock_order`.
/// @param arms Array of select arms.
/// @param count Number of elements in @p arms.
void unlock_arms(SelectArm* arms, std::uint32_t count) TULIA_UNCHECKED_LOCKING {
  const Channel* before = nullptr;
  for (std::uint32_t i = 0; i < count; ++i) {
    Channel* const ch = arms[arms[i].lock_order].channel;
    if (ch != before)
      ch->lock().release();
    before = ch;
  }
}

} // namespace tulia::rt
