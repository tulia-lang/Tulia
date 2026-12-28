/// @file
/// @brief Waiting for a change of a descriptor.

#include "descriptor.hpp"

#include "timer_heap.hpp"

#include "tulia/runtime/coroutine_layout.h"

#include <algorithm>

namespace tulia::rt {

using sync::LockScope;

bool Descriptor::has_changed_or_link(Side side, std::uint32_t seen, WaitNode& node) {
  const LockScope scope(lock_);
  SideState& state = sides_[index(side)];
  if (state.changes.load(std::memory_order_relaxed) != seen)
    return true;
  state.waiters.append(node);
  return false;
}

void Descriptor::unlink(Side side, WaitNode& node) {
  const LockScope scope(lock_);
  sides_[index(side)].waiters.remove(node);
}

WaitNode** Descriptor::claim_waiters(Side side, WaitNode** chain) {
  const LockScope scope(lock_);
  SideState& state = sides_[index(side)];
  state.changes.fetch_add(1);
  *chain = state.waiters.claim_all();
  while (*chain != nullptr)
    chain = &(*chain)->next;
  return chain;
}

bool Descriptor::does_anybody_wait() {
  const LockScope scope(lock_);
  return !sides_[0].waiters.empty() || !sides_[1].waiters.empty();
}

bool WatchedDescriptors::does_anybody_wait() {
  if (!any())
    return false;
  const LockScope scope(lock_);
  return std::ranges::any_of(all_,
                             [](Descriptor& descriptor) { return descriptor.does_anybody_wait(); });
}

Descriptor* WatchedDescriptors::open(Poller& poller, int fd, int& error) {
  const LockScope scope(lock_);
  if (free_.empty())
    free_.push_back(&all_.emplace_back());
  Descriptor& descriptor = *free_.back();
  descriptor.fd_ = fd;
  error = poller.watch(fd, descriptor);
  if (error != 0)
    return nullptr;
  free_.pop_back();
  open_count_.fetch_add(1);
  return &descriptor;
}

void WatchedDescriptors::close(Poller& poller, Descriptor& descriptor) {
  poller.forget(descriptor.fd_);
  const LockScope scope(lock_);
  free_.push_back(&descriptor);
  open_count_.fetch_sub(1);
}

bool ReadinessOperation::start(Descriptor* descriptor, Side side, std::uint32_t seen) {
  if (was_cancelled_before())
    return false;
  descriptor_ = descriptor;
  side_ = side;
  node_.record = &record_;
  return !descriptor->has_changed_or_link(side, seen, node_) && stop_until_woken();
}

bool ReadinessOperation::finish(Nothing& /*out*/) {
  if (was_cancelled() && descriptor_ != nullptr)
    descriptor_->unlink(side_, node_);
  return end();
}

#if !defined(TULIA_RT_SIMULATED)
static_assert(sizeof(ReadinessWithinOperation) <= TULIA_WAIT_OPERATION_BYTES);
#endif

bool ReadinessWithinOperation::start(Descriptor* descriptor, Side side, std::uint32_t seen,
                                     std::int64_t deadline_ns) {
  if (was_cancelled_before())
    return false;
  descriptor_ = descriptor;
  side_ = side;
  seen_ = seen;
  if (descriptor->changes(side) != seen)
    return false;
  if (deadline_ns <= sync::now_ns())
    return false;
  io_node_.record = &record_;
  io_node_.index = 0;
  if (descriptor->has_changed_or_link(side, seen, io_node_)) {
    io_node_.record = nullptr;
    return false;
  }
  timer_.record = &record_;
  timer_.index = 1;
  timer_.deadline_ns = deadline_ns;
  start_timer(timer_);
  return stop_until_woken();
}

bool ReadinessWithinOperation::finish(std::int32_t& ready) {
  if (io_node_.record != nullptr)
    descriptor_->unlink(side_, io_node_);
  if (timer_.record != nullptr)
    stop_timer(timer_);
  // Readiness beats deadline on ties.
  ready = descriptor_ != nullptr && descriptor_->changes(side_) != seen_ ? 1 : 0;
  return end();
}

} // namespace tulia::rt
