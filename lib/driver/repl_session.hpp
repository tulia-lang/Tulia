/// @file
/// @brief Persistent REPL session child process runner and parent process controller.

#ifndef TULIA_LIB_DRIVER_REPL_SESSION_HPP
#define TULIA_LIB_DRIVER_REPL_SESSION_HPP

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <sys/types.h>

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
  bool child_died = false;  ///< `true` when the child exited, trapped, or crashed.
  std::int64_t status = 0;  ///< Return status when `!child_died`.
  std::string display_text; ///< Captured `{:r}` text when `capture_str` was set.
  ChildExitInfo exit_info;  ///< Populated when `child_died == true`.
};

/// @brief Callback receiving asynchronous stdout/stderr chunks from the session child.
using OutputCallback = std::function<void(bool is_stderr, std::string_view chunk)>;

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

  /// @brief Binds a JIT destructor symbol (`void(ptr)`) to a previously allocated variable slot.
  /// @param storage_sym Slot storage symbol name.
  /// @param dtor_sym Destructor symbol name.
  /// @param dylib_name Optional per-line JITDylib name.
  /// @return Empty expected on success, or an error string.
  [[nodiscard]] std::expected<void, std::string> bind_slot_dtor(std::string_view storage_sym,
                                                                std::string_view dtor_sym,
                                                                std::string_view dylib_name = {});

  /// @brief Executes a compiled line entry symbol on the child's coroutine scheduler while
  ///        forwarding program stdout/stderr asynchronously.
  /// @param entry_sym Entry symbol to invoke.
  /// @param capture_str When `true`, invokes via `run_str` to capture formatted expression text.
  /// @param on_output Callback invoked for stdout/stderr chunks as they arrive.
  /// @param dylib_name Optional per-line JITDylib name.
  /// @return RunLineOutcome on completion or child death, or an IPC error string.
  [[nodiscard]] std::expected<RunLineOutcome, std::string>
  run_line(std::string_view entry_sym, bool capture_str, const OutputCallback& on_output,
           std::string_view dylib_name = {});

  /// @brief Immediately runs the destructor of @p storage_sym (if live) and marks the slot dead.
  /// @param storage_sym Slot storage symbol name.
  /// @param on_output Callback invoked for stdout/stderr chunks produced by the destructor.
  /// @return RunLineOutcome (indicating whether the destructor trapped/died), or an IPC error.
  [[nodiscard]] std::expected<RunLineOutcome, std::string>
  drop_slot(std::string_view storage_sym, const OutputCallback& on_output);

  /// @brief Requests clean shutdown (running reverse-order destructors), drains output, and reaps
  ///        the child process.
  /// @param on_output Optional callback receiving output printed by destructors.
  void shutdown(const OutputCallback& on_output = {});

  /// @brief Checks without blocking whether the child has already exited externally (e.g. SIGKILL).
  /// @param on_output Optional callback to drain remaining output if the child died.
  /// @return ChildExitInfo if the child died, or `ChildExitKind::None` if still alive.
  [[nodiscard]] ChildExitInfo poll_exit(const OutputCallback& on_output = {});

private:
  pid_t pid_ = 0;
  int proto_write_fd_ = -1;
  int proto_read_fd_ = -1;
  int stdout_fd_ = -1;
  int stderr_fd_ = -1;

  void close_fds() noexcept;
  void drain_pipes(const OutputCallback& on_output, std::string* stderr_capture, bool until_eof);
  ChildExitInfo reap_child(const OutputCallback& on_output, std::string captured_stderr);
};

/// @brief Entry point for the internal `tulia --repl-session <read_fd> <write_fd>` child process.
/// @param read_fd Protocol pipe read descriptor.
/// @param write_fd Protocol pipe write descriptor.
/// @return Process exit code (`0` on clean shutdown).
[[nodiscard]] int run_repl_session_child(int read_fd, int write_fd);

} // namespace tulia::driver::repl

#endif // TULIA_LIB_DRIVER_REPL_SESSION_HPP
