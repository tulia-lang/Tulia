/// @file
/// @brief Implementation of the opt-in live coroutine task registry.

#include "task_registry.hpp"

#include "race_view.hpp"

#include <vector>

namespace tulia::rt {

using sync::LockScope;

void TaskRegistry::add(Task& task) {
  const Hidden from_race_detector;
  const LockScope scope(lock_);
  task.private_.id = next_id_++;
  task.private_.spawn_line = current_line_.load();
  task.previous_tracked = last_;
  task.next_tracked = nullptr;
  if (last_ != nullptr)
    last_->next_tracked = &task;
  else
    first_ = &task;
  last_ = &task;
}

void TaskRegistry::remove(Task& task) {
  const Hidden from_race_detector;
  const LockScope scope(lock_);
  (task.previous_tracked != nullptr ? task.previous_tracked->next_tracked : first_) =
      task.next_tracked;
  (task.next_tracked != nullptr ? task.next_tracked->previous_tracked : last_) =
      task.previous_tracked;
  task.previous_tracked = nullptr;
  task.next_tracked = nullptr;
  if (first_ == nullptr && waiting_ != nullptr)
    waiting_->wake();
}

std::vector<TaskReference> TaskRegistry::list() {
  const Hidden from_race_detector;
  const LockScope scope(lock_);
  std::vector<TaskReference> tasks;
  for (Task* task = first_; task != nullptr; task = task->next_tracked)
    tasks.emplace_back(*task);
  return tasks;
}

TaskReference TaskRegistry::find(std::uint64_t id) {
  if (id == 0)
    return {};
  const Hidden from_race_detector;
  const LockScope scope(lock_);
  for (Task* task = first_; task != nullptr; task = task->next_tracked) {
    if (task->private_.id == id)
      return TaskReference(*task);
  }
  return {};
}

std::vector<TaskReference> TaskRegistry::cancel_all() {
  std::vector<TaskReference> tasks = list();
  for (const TaskReference& task : tasks) {
    // Visible reference handoff for ThreadSanitizer, matching DetachedTasks::cancel_all().
    task->add_reference();
    task->request_cancel();
    task->drop_reference();
  }
  return tasks;
}

bool TaskRegistry::wait_until_none(std::int64_t deadline_ns) {
  sync::Signal all_ended;
  {
    const LockScope scope(lock_);
    if (first_ == nullptr)
      return true;
    waiting_ = &all_ended;
  }
  for (;;) {
    const bool in_time = all_ended.sleep_until(deadline_ns);
    const LockScope scope(lock_);
    if (first_ != nullptr && in_time)
      continue;
    waiting_ = nullptr;
    return first_ == nullptr;
  }
}

} // namespace tulia::rt
