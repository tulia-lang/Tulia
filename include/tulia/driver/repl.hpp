/// @file
/// @brief Persistent interactive REPL session backed by an isolated session child process.

#ifndef TULIA_DRIVER_REPL_HPP
#define TULIA_DRIVER_REPL_HPP

#include "tulia/support/file_read.hpp"

#include <cstddef>
#include <filesystem>
#include <istream>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>
#include <sys/types.h>

namespace tulia::support {
class Logger;
} // namespace tulia::support

namespace tulia::driver {

/// @brief Stateful interactive read-eval-print session compiling each line once and running it
///        inside a persistent child session process with fixed-address variable storage.
class ReplSession {
public:
  /// @brief Constructs a new empty REPL session.
  /// @param logger Optional compiler logger for diagnostic tracing.
  /// @param session_executable Optional path to the `tulia` binary used to spawn the session child
  ///        (defaults to `/proc/self/exe` or `TULIA_REPL_BIN`).
  /// @param std_path Optional override for the standard library directory.
  /// @param file_size_limit Maximum file size for `@load` (`0` = unlimited).
  /// @param root Directory from which the project is looked for; the current one when empty.
  explicit ReplSession(support::Logger* logger = nullptr,
                       std::filesystem::path session_executable = {}, std::string std_path = {},
                       std::uintmax_t file_size_limit = support::kDefaultFileSizeLimit,
                       std::filesystem::path root = {});

  /// @brief Shuts down the session child process cleanly (running reverse-order destructors).
  ~ReplSession();

  ReplSession(const ReplSession&) = delete;
  ReplSession& operator=(const ReplSession&) = delete;

  /// @brief Checks whether accumulated source @p src has balanced delimiters, strings, and nested
  ///        block comments.
  /// @param src Accumulated input buffer.
  /// @return `true` when ready to evaluate, `false` when more lines are needed.
  [[nodiscard]] static bool is_input_complete(std::string_view src) noexcept;

  /// @brief Evaluates a single complete REPL snippet or `@command`.
  /// @param input Complete input snippet or command.
  /// @param out Output stream for expression values, types, program stdout, and notices.
  /// @param err Error stream for caret diagnostics, program stderr, and runtime notices.
  /// @return `0` on success, `1` on error, or `-1` when `@quit` / bare `exit` is requested.
  [[nodiscard]] int eval_line(std::string_view input, std::ostream& out, std::ostream& err);

  /// @brief Runs the interactive prompt loop until EOF or quit.
  /// @param in Input stream.
  /// @param out Output stream.
  /// @param err Error stream.
  /// @param interactive Whether to show prompts / enable terminal handling.
  /// @param plain Force plain line-oriented output even on a TTY (`--plain`).
  /// @param no_history Disable reading and writing the persistent history file (`--no-history`).
  /// @return `0` on clean exit, `1` on EOF with unclosed input.
  [[nodiscard]] int run(std::istream& in, std::ostream& out, std::ostream& err,
                        bool interactive = false, bool plain = false, bool no_history = false);

  /// @brief Shuts down the session child, drops all variables in reverse order, and clears all
  ///        accumulated imports, declarations, and bindings.
  void reset();

  /// @brief Returns the OS process ID of the active session child process, or `0` if not started.
  /// @return Child PID.
  [[nodiscard]] pid_t session_pid() const noexcept;

  /// @brief Sets an optional non-blocking file descriptor whose readable bytes simulate Ctrl-C
  ///        (`SIGINT`) during `eval_line()`. Primarily used by automated tests.
  /// @param fd Pipe read descriptor, or `-1` to disable.
  void set_interrupt_fd(int fd) noexcept;

  /// @brief Drains any pending asynchronous stdout/stderr output from background tasks and checks
  ///        whether the session child trapped or exited in the background.
  /// @param out Output stream for background stdout.
  /// @param err Error stream for background stderr and restart notices.
  void drain_background_output(std::ostream& out, std::ostream& err);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace tulia::driver

#endif // TULIA_DRIVER_REPL_HPP
