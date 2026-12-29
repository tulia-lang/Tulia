/// @file
/// @brief C ABI hooks for the interactive REPL session process (live task tracking, cancellation,
///        and deadlock-safe control thread accounting).
#ifndef TULIA_RUNTIME_RT_REPL_H
#define TULIA_RUNTIME_RT_REPL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Snapshot of one live coroutine task for `@tasks` and `@tasks <id>`.
typedef struct TuliaReplTaskInfo {
  uint64_t id;                ///< Monotonic task identifier (>= 1).
  uint64_t spawn_line;        ///< REPL line number that spawned this task (0 if unknown).
  const char* entry_function; ///< Raw symbol name of the task's first function (may be null).
  uint32_t state;           ///< Numeric TaskState (0=Queued,1=Running,2=Woken,3=Suspended,4=Done).
  uint8_t cancel_requested; ///< Non-zero if cancellation has been requested.
  uint8_t is_waiting;       ///< Non-zero if currently suspended in a wait.
  uint8_t wait_kind;        ///< Numeric WaitKind when is_waiting != 0.
  int64_t wait_since_ns;    ///< Monotonic timestamp when current wait began (0 if not waiting).
  int64_t now_ns;           ///< Monotonic timestamp when snapshot was taken.
  uintptr_t started_at;     ///< Code address of the `cor` expression that started this task.
} TuliaReplTaskInfo;

/// @brief Callback invoked once per live task during `tulia_rt_repl_list_tasks`.
typedef void (*TuliaReplTaskVisitor)(const TuliaReplTaskInfo* info, void* user_data);

/// @brief Forces stdout to flush on every print call (used by REPL session child processes whose
///        stdout is a pipe so background task output appears immediately).
void tulia_rt_stdout_set_flush_each_print(void);

/// @brief Initializes REPL session mode on the runtime scheduler: enables live task tracking,
///        registers background-task trap attribution, and accounts for @p extra_known_threads in
///        deadlock detection without weakening `RT0026` for normal programs.
/// @param extra_known_threads Number of dedicated REPL control/IPC threads in the child process.
void tulia_rt_repl_init_session(uint64_t extra_known_threads);

/// @brief Records the current REPL input line number so tasks spawned during it carry line origin.
/// @param line_number 1-based REPL input line number.
void tulia_rt_repl_set_line(uint64_t line_number);

/// @brief Requests cancellation of only the currently executing REPL line's main task, leaving
///        background tasks from earlier lines untouched. Safe to call from any thread.
/// @return 1 if a running line task was found and cancel was requested, 0 otherwise.
int32_t tulia_rt_repl_cancel_main_task(void);

/// @brief Reports whether the most recently completed REPL line ended due to cancellation.
/// @return 1 if the last line was cancelled, 0 otherwise.
int32_t tulia_rt_repl_last_line_was_cancelled(void);

/// @brief Requests cancellation of the live task with identifier @p task_id.
/// @param task_id Monotonic task identifier shown by `@tasks`.
/// @return 1 if the task was found and cancel was requested, 0 if not found or already done.
int32_t tulia_rt_repl_cancel_task(uint64_t task_id);

/// @brief Takes a consistent snapshot of all live tracked tasks and invokes @p visitor for each.
/// @param visitor Callback receiving each task's info.
/// @param user_data Opaque pointer forwarded to @p visitor.
void tulia_rt_repl_list_tasks(TuliaReplTaskVisitor visitor, void* user_data);

/// @brief Inspects a single live task by @p task_id, filling @p out_info and writing a
/// human-readable
///        wait/call context into @p detail_buf.
/// @param task_id Monotonic task identifier.
/// @param out_info Receives task metadata when found (may be null).
/// @param detail_buf Buffer receiving null-terminated context text (may be null).
/// @param detail_cap Capacity of @p detail_buf in bytes.
/// @return 1 if the task was found, 0 otherwise.
int32_t tulia_rt_repl_inspect_task(uint64_t task_id, TuliaReplTaskInfo* out_info, char* detail_buf,
                                   uint64_t detail_cap);

/// @brief Cancels all live tracked and detached tasks and waits up to the configured `ExitWait`
///        timeout before session shutdown runs slot destructors.
/// @param summary_buf Optional buffer receiving a null-terminated notice naming cancelled tasks
///        (and any timeout warning).
/// @param summary_cap Capacity of @p summary_buf in bytes.
/// @return 1 if all live tasks finished within `ExitWait`, 0 if some timed out and are still live.
int32_t tulia_rt_repl_shutdown_tasks(char* summary_buf, uint64_t summary_cap);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // TULIA_RUNTIME_RT_REPL_H
