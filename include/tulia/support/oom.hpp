/// @file
/// @brief Clean out-of-memory handling for `tulia` under `-fno-exceptions`.
///
/// Installs a `std::new_handler` that writes a diagnostic naming the active compiler phase and
/// file directly to `stderr` without heap allocation, unlinks any registered partial output files,
/// and exits cleanly with status `1` instead of aborting with `SIGABRT`.

#ifndef TULIA_SUPPORT_OOM_HPP
#define TULIA_SUPPORT_OOM_HPP

#include <cstddef>
#include <string_view>

namespace tulia::support {

/// @brief Installs the process-wide `tulia` out-of-memory handler via `std::set_new_handler`.
void install_compiler_oom_handler() noexcept;

/// @brief Records the active compiler phase and file path for out-of-memory diagnostics.
///
/// Uses fixed stack/thread-local buffers and performs zero heap allocation.
class ScopedOomContext {
public:
  /// @brief Pushes @p phase and optional @p file as the active OOM context on this thread.
  /// @param phase Short action description such as `"reading"` or `"compiling"`.
  /// @param file Optional file path being processed.
  explicit ScopedOomContext(std::string_view phase, std::string_view file = {}) noexcept;

  /// @brief Restores the previous OOM context on this thread.
  ~ScopedOomContext() noexcept;

  ScopedOomContext(const ScopedOomContext&) = delete;
  ScopedOomContext& operator=(const ScopedOomContext&) = delete;

private:
  char prev_phase_[64]{};
  char prev_file_[512]{};
};

/// @brief Registers a partial output or temp file path to unlink if the compiler runs out of
///        memory before the file is finalized.
class ScopedOomCleanupPath {
public:
  /// @brief Registers @p path for cleanup on OOM until destroyed or disarm()ed.
  /// @param path Filesystem path to unlink on OOM.
  explicit ScopedOomCleanupPath(std::string_view path) noexcept;

  /// @brief Unregisters the path without removing the file.
  ~ScopedOomCleanupPath() noexcept;

  /// @brief Unregisters the path early (e.g. once finalized).
  void disarm() noexcept;

  ScopedOomCleanupPath(const ScopedOomCleanupPath&) = delete;
  ScopedOomCleanupPath& operator=(const ScopedOomCleanupPath&) = delete;

private:
  std::size_t slot_;
};

} // namespace tulia::support

#endif // TULIA_SUPPORT_OOM_HPP
