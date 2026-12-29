/// @file
/// @brief Opt-in registry of all live coroutine tasks (detached, handle-held, and subtasks).
///
/// Purpose: tracks every task started via `cor` when enabled (by a REPL session or debugger),
/// assigning monotonic IDs and recording spawn line origin without touching normal program overhead
/// when disabled.
///
/// Locks: never taken while holding a `Task`'s lock; callers release `lock_` before inspecting
/// returned `TaskReference` objects.
#ifndef TULIA_RUNTIME_CORO_TASK_REGISTRY_HPP
#define TULIA_RUNTIME_CORO_TASK_REGISTRY_HPP

#include "sync_layer.hpp"
#include "task.hpp"

#include <cstdint>
#include <vector>

namespace tulia::rt {

/// @brief Live registry of all started tasks when tracking is enabled.
class TaskRegistry {
public:
  /// @brief Enables or disables tracking for subsequently started tasks.
  /// @param on True to enable tracking.
  void set_enabled(bool on) noexcept {
    enabled_.store(on);
  }

  /// @brief Whether task tracking is enabled.
  /// @return True when enabled.
  [[nodiscard]] bool enabled() const noexcept {
    return enabled_.load();
  }

  /// @brief Sets the current REPL line number attached to newly started tasks.
  /// @param line 1-based line number.
  void set_current_line(std::uint64_t line) noexcept {
    current_line_.store(line);
  }

  /// @brief Assigns a monotonic ID and links @p task into the live list.
  /// @param task Task about to be submitted.
  void add(Task& task) TULIA_EXCLUDES(lock_);

  /// @brief Unlinks @p task when it finishes.
  /// @param task Task previously passed to add().
  void remove(Task& task) TULIA_EXCLUDES(lock_);

  /// @brief Returns references to all currently live tracked tasks (oldest first).
  /// @return Snapshot vector of TaskReference.
  [[nodiscard]] std::vector<TaskReference> list() TULIA_EXCLUDES(lock_);

  /// @brief Finds a live tracked task by its monotonic @p id.
  /// @param id Task identifier (>= 1).
  /// @return TaskReference if still live, or empty TaskReference if not found.
  [[nodiscard]] TaskReference find(std::uint64_t id) TULIA_EXCLUDES(lock_);

  /// @brief Cancels all currently live tracked tasks.
  /// @return Snapshot of tasks that were live when cancellation was requested.
  [[nodiscard]] std::vector<TaskReference> cancel_all() TULIA_EXCLUDES(lock_);

  /// @brief Waits until all tracked tasks have finished or @p deadline_ns is reached.
  /// @param deadline_ns Monotonic deadline by `sync::now_ns()`.
  /// @return True if no tracked tasks remain.
  [[nodiscard]] bool wait_until_none(std::int64_t deadline_ns) TULIA_EXCLUDES(lock_);

private:
  sync::Atomic<bool> enabled_{false};
  sync::Atomic<std::uint64_t> current_line_{0};
  sync::Lock lock_;
  std::uint64_t next_id_ TULIA_GUARDED_BY(lock_) = 1;
  Task* first_ TULIA_GUARDED_BY(lock_) = nullptr;
  Task* last_ TULIA_GUARDED_BY(lock_) = nullptr;
  sync::Signal* waiting_ TULIA_GUARDED_BY(lock_) = nullptr;
};

} // namespace tulia::rt

#endif // TULIA_RUNTIME_CORO_TASK_REGISTRY_HPP
