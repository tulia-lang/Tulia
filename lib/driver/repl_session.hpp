/// @file
/// @brief Persistent REPL session child process runner and parent process controller.

#ifndef TULIA_LIB_DRIVER_REPL_SESSION_HPP
#define TULIA_LIB_DRIVER_REPL_SESSION_HPP

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <vector>

namespace tulia::driver::repl {

/// @brief How a session child process terminated when it exited unexpectedly.
enum class ChildExitKind {
  None,      ///< Child is still running.
  CleanExit, ///< Child exited normally (e.g. `process.exit(code)`).
  Trap,      ///< Child trapped (e.g. panic / bounds check / overflow).
  Signal,    ///< Child was terminated by an OS signal (e.g. `SIGKILL`, `SIGSEGV`).
};

/// @brief Detailed status of an unexpected session child termination.
struct ChildExitInfo {
  ChildExitKind kind = ChildExitKind::None; ///< Termination classification.
  int exit_code = 0;                        ///< Exit status when `CleanExit`.
  int signal_num = 0;                       ///< Signal number when `Trap` or `Signal`.
  std::string stderr_tail;                  ///< Captured stderr output from the crash/trap.
};

/// @brief Outcome of running one compiled line in the session child process.
struct RunLineOutcome {
  bool child_died = false;       ///< `true` when the child exited, trapped, or crashed.
  bool cancelled = false;        ///< `true` when the line was cancelled cooperatively via Ctrl-C.
  bool interrupted_kill = false; ///< `true` when a second Ctrl-C force-restarted a stuck line.
  std::int64_t status = 0;       ///< Return status when `!child_died`.
  std::string display_text;      ///< Captured `{:r}` text when `capture_str` was set.
  ChildExitInfo exit_info;       ///< Populated when `child_died == true`.
};

/// @brief Snapshot of one live coroutine task returned by `@tasks` / `@tasks <id>`.
struct TaskSnapshot {
  std::uint64_t id = 0;              ///< Monotonic task identifier.
  std::uint64_t spawn_line = 0;      ///< REPL line number that spawned this task.
  std::string function_name;         ///< Human-readable entry function name.
  std::uint32_t state = 0;           ///< Numeric TaskState.
  bool cancel_requested = false;     ///< Whether cancellation has been requested.
  bool is_waiting = false;           ///< Whether currently suspended in a wait.
  std::uint8_t wait_kind = 0;        ///< Numeric WaitKind when `is_waiting` is true.
  std::int64_t wait_duration_ms = 0; ///< Elapsed wait time in milliseconds when `is_waiting`.
  std::string detail;                ///< Detailed wait/call context (populated by `inspect_task`).
};

/// @brief Callback receiving asynchronous stdout/stderr chunks from the session child.
using OutputCallback = std::function<void(bool is_stderr, std::string_view chunk)>;

/// @brief Callback receiving REPL diagnostic/status notices during execution (e.g. Ctrl-C hints).
using NoticeCallback = std::function<void(std::string_view text)>;

/// @brief Callback invoked during `run_line()` when an extra input fd becomes readable or on
///        periodic tick (keeps the full-screen UI responsive during heavy program output).
using ExecPollCallback = std::function<void(bool readable, bool hup)>;

/// @brief Parent-side handle to one live REPL session child process.
class ReplChildProcess {
public:
  ReplChildProcess() = default;
  ~ReplChildProcess();

  ReplChildProcess(const ReplChildProcess&) = delete;
  ReplChildProcess& operator=(const ReplChildProcess&) = delete;

  /// @brief Spawns a fresh session child process using @p executable (`tulia --repl-session`).
  /// @param executable Path to the `tulia` binary.
  /// @return Empty expected on success, or an OS error message.
  [[nodiscard]] std::expected<void, std::string> start(const std::filesystem::path& executable);

  /// @brief Returns `true` if a child process is currently alive.
  /// @return Whether the session process is running.
  [[nodiscard]] bool is_running() const noexcept {
    return pid_ > 0;
  }

  /// @brief Returns the OS process ID of the active child, or `0` if not running.
  /// @return Child PID.
  [[nodiscard]] pid_t pid() const noexcept {
    return pid_;
  }

  /// @brief Allocates a fixed heap variable slot and binds its symbols in the child's `LLJIT`.
  /// @param storage_sym Storage symbol name (e.g. `__repl_var_0`).
  /// @param alive_sym 1-byte liveness flag symbol name (e.g. `__repl_alive_0`).
  /// @param size Storage size in bytes.
  /// @param align Required alignment in bytes.
  /// @return Empty expected on success, or an error string.
  [[nodiscard]] std::expected<void, std::string> alloc_slot(std::string_view storage_sym,
                                                            std::string_view alive_sym,
                                                            std::size_t size, std::size_t align);

  /// @brief Loads an in-memory native `.o` buffer into the child's persistent `LLJIT`.
  /// @param name Logical buffer name.
  /// @param obj Raw object bytes.
  /// @param dylib_name Optional per-line JITDylib name (empty = main JITDylib).
  /// @return Empty expected on success, or an error string.
  [[nodiscard]] std::expected<void, std::string> load_object(std::string_view name,
                                                             std::span<const std::byte> obj,
                                                             std::string_view dylib_name = {});

  /// @brief Lets the modules that are loaded from now on take the place of older ones.
  ///
  /// Values, closures, and tasks that exist keep the code that they have.
  /// @return Empty expected on success, or an error string.
  [[nodiscard]] std::expected<void, std::string> begin_layer();

  /// @brief Binds a JIT destructor symbol (`void(ptr)`) to a previously allocated variable slot.
  /// @param storage_sym Slot storage symbol name.
  /// @param dtor_sym Destructor symbol name.
  /// @param dylib_name Optional per-line JITDylib name.
  /// @return Empty expected on success, or an error string.
  [[nodiscard]] std::expected<void, std::string> bind_slot_dtor(std::string_view storage_sym,
                                                                std::string_view dtor_sym,
                                                                std::string_view dylib_name = {});

  /// @brief Records the current REPL line number in the child so spawned tasks carry line origin.
  /// @param line_number 1-based REPL input line number.
  /// @return Empty expected on success, or an IPC error string.
  [[nodiscard]] std::expected<void, std::string> set_line(std::uint64_t line_number);

  /// @brief Executes a compiled line entry symbol on the child's coroutine scheduler while
  ///        forwarding program stdout/stderr asynchronously.
  /// @param entry_sym Entry symbol to invoke.
  /// @param capture_str When `true`, invokes via `run_str` to capture formatted expression text.
  /// @param on_output Callback invoked for stdout/stderr chunks as they arrive.
  /// @param dylib_name Optional per-line JITDylib name.
  /// @param interrupt_fd Optional non-blocking pipe read fd receiving a byte on each `SIGINT`.
  /// @param on_notice Optional callback receiving Ctrl-C status notices.
  /// @param extra_poll_fd Optional additional readable fd polled during execution (e.g. raw tty).
  /// @param on_extra_poll Optional callback invoked when @p extra_poll_fd is readable or on tick.
  /// @return RunLineOutcome on completion or child death, or an IPC error string.
  [[nodiscard]] std::expected<RunLineOutcome, std::string>
  run_line(std::string_view entry_sym, bool capture_str, const OutputCallback& on_output,
           std::string_view dylib_name = {}, int interrupt_fd = -1,
           const NoticeCallback& on_notice = {}, int extra_poll_fd = -1,
           const ExecPollCallback& on_extra_poll = {});

  /// @brief Sends `CancelLine` over the control channel to cancel only the currently running line.
  /// @return `true` if a running line task was cancelled, `false` otherwise, or an IPC error.
  [[nodiscard]] std::expected<bool, std::string> cancel_running_line();

  /// @brief Queries all live tracked tasks over the control channel.
  /// @return Vector of live task snapshots, or an IPC error string.
  [[nodiscard]] std::expected<std::vector<TaskSnapshot>, std::string> list_tasks();

  /// @brief Queries detailed wait/call context for task @p task_id over the control channel.
  /// @param task_id Monotonic task identifier.
  /// @return TaskSnapshot if found, `std::nullopt` if not found, or an IPC error string.
  [[nodiscard]] std::expected<std::optional<TaskSnapshot>, std::string>
  inspect_task(std::uint64_t task_id);

  /// @brief Cancels live task @p task_id over the control channel.
  /// @param task_id Monotonic task identifier.
  /// @return `true` if the task was found and cancelled, `false` if not running, or an IPC error.
  [[nodiscard]] std::expected<bool, std::string> cancel_task(std::uint64_t task_id);

  /// @brief Immediately runs the destructor of @p storage_sym (if live) and marks the slot dead.
  /// @param storage_sym Slot storage symbol name.
  /// @param on_output Callback invoked for stdout/stderr chunks produced by the destructor.
  /// @return RunLineOutcome (indicating whether the destructor trapped/died), or an IPC error.
  [[nodiscard]] std::expected<RunLineOutcome, std::string>
  drop_slot(std::string_view storage_sym, const OutputCallback& on_output);

  /// @brief Requests clean shutdown (cancelling tasks under `ExitWait` and running reverse-order
  ///        destructors), drains output, and reaps the child process.
  /// @param on_output Optional callback receiving output printed by tasks/destructors.
  /// @return Summary notice naming cancelled background tasks (or empty if none).
  std::string shutdown(const OutputCallback& on_output = {});

  /// @brief Forcefully terminates and reaps the child process (used on double Ctrl-C).
  /// @param on_output Optional callback to drain remaining output.
  /// @return ChildExitInfo describing the termination.
  ChildExitInfo kill_and_reap(const OutputCallback& on_output = {});

  /// @brief Non-blockingly drains any available stdout/stderr output from background tasks.
  /// @param on_output Callback receiving stdout/stderr chunks.
  void drain_output(const OutputCallback& on_output);

  /// @brief Checks without blocking whether the child has already exited externally (e.g. SIGKILL
  ///        or a trap in a background task).
  /// @param on_output Optional callback to drain remaining output if the child died.
  /// @return ChildExitInfo if the child died, or `ChildExitKind::None` if still alive.
  [[nodiscard]] ChildExitInfo poll_exit(const OutputCallback& on_output = {});

  /// @brief Returns the child stdout pipe read fd (or `-1` if not running), for `poll()` at prompt.
  /// @return File descriptor or `-1`.
  [[nodiscard]] int stdout_fd() const noexcept {
    return stdout_fd_;
  }

  /// @brief Returns the child stderr pipe read fd (or `-1` if not running), for `poll()` at prompt.
  /// @return File descriptor or `-1`.
  [[nodiscard]] int stderr_fd() const noexcept {
    return stderr_fd_;
  }

  /// @brief Returns the child protocol read fd (or `-1` if not running), for `poll()` at prompt.
  /// @return File descriptor or `-1`.
  [[nodiscard]] int proto_read_fd() const noexcept {
    return proto_read_fd_;
  }

private:
  pid_t pid_ = 0;
  int proto_write_fd_ = -1;
  int proto_read_fd_ = -1;
  int ctrl_write_fd_ = -1;
  int ctrl_read_fd_ = -1;
  int stdout_fd_ = -1;
  int stderr_fd_ = -1;

  void close_fds() noexcept;
  void drain_pipes(const OutputCallback& on_output, std::string* stderr_capture, bool until_eof);
  ChildExitInfo reap_child(const OutputCallback& on_output, std::string captured_stderr);
};

/// @brief Entry point for the internal
///        `tulia --repl-session <read_fd> <write_fd> [<ctrl_read_fd> <ctrl_write_fd>]` child.
/// @param read_fd Protocol pipe read descriptor.
/// @param write_fd Protocol pipe write descriptor.
/// @param ctrl_read_fd Optional control pipe read descriptor (`-1` if unused).
/// @param ctrl_write_fd Optional control pipe write descriptor (`-1` if unused).
/// @return Process exit code (`0` on clean shutdown).
[[nodiscard]] int run_repl_session_child(int read_fd, int write_fd, int ctrl_read_fd = -1,
                                         int ctrl_write_fd = -1);

} // namespace tulia::driver::repl

#endif // TULIA_LIB_DRIVER_REPL_SESSION_HPP
