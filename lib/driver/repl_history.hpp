/// @file
/// @brief Concurrent-safe framed REPL history file with dedicated companion lockfile.

#ifndef TULIA_LIB_DRIVER_REPL_HISTORY_HPP
#define TULIA_LIB_DRIVER_REPL_HISTORY_HPP

#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tulia::driver::repl {

/// Default maximum number of persisted REPL history entries.
inline constexpr std::size_t kMaxHistoryEntries = 10'000;

/// @brief Resolves the default history path (`$XDG_STATE_HOME/tulia/repl_history`, else
///        `$HOME/.local/state/tulia/repl_history`).
/// @return Resolved path, or `std::nullopt` when neither environment variable is set.
[[nodiscard]] std::optional<std::filesystem::path> default_history_path();

/// @brief Encodes a possibly multi-line history entry into a single escaped record line.
/// @param entry Raw user input entry.
/// @return Single-line escaped encoding without raw `\n`, `\r`, or `\0`.
[[nodiscard]] std::string encode_history_entry(std::string_view entry);

/// @brief Decodes one single-line escaped history record back into its original text.
/// @param line Single record line without trailing `\n`.
/// @return Decoded entry, or `std::nullopt` when @p line is damaged or truncated.
[[nodiscard]] std::optional<std::string> decode_history_entry(std::string_view line);

/// @brief Persistent REPL history store with escaped multi-line framing, mode `0600`, leading-space
///        exclusion, entry cap, and `flock` synchronization on a companion `.lock` file.
class ReplHistory {
public:
  /// @brief Constructs a history store backed by @p path (empty disables persistence).
  /// @param path History file path, or empty for in-memory only.
  /// @param max_entries Maximum retained entries (defaults to `kMaxHistoryEntries`).
  explicit ReplHistory(std::filesystem::path path = {},
                       std::size_t max_entries = kMaxHistoryEntries);

  /// @brief Loads existing history entries from disk under the companion lockfile.
  ///
  /// Damaged or truncated lines are skipped cleanly. Unwritable or missing paths fall back to
  /// in-memory history and populate `take_notice()`.
  /// @return Empty expected on success, or an error description on fallback.
  std::expected<void, std::string> load();

  /// @brief Records @p entry in memory and appends it to disk if persistent and eligible.
  ///
  /// Empty entries, whitespace-only entries, and entries starting with ASCII space `' '` are not
  /// persisted. Compacts atomically via temp file + `rename()` under the companion `.lock` inode
  /// when the file exceeds `max_entries`.
  /// @param entry Raw user input text.
  /// @return Empty expected on success, or an error description if disk persistence failed.
  std::expected<void, std::string> append(std::string_view entry);

  /// @brief Returns all loaded/recorded history entries in chronological order.
  /// @return Const reference to entry list.
  [[nodiscard]] const std::vector<std::string>& entries() const noexcept {
    return entries_;
  }

  /// @brief Searches backward from @p start_index for an entry containing @p query.
  /// @param query Substring to match.
  /// @param start_index Starting index (clamped to `entries().size() - 1`).
  /// @return Matching entry index, or `std::nullopt` if no match exists.
  [[nodiscard]] std::optional<std::size_t> search_backward(std::string_view query,
                                                           std::size_t start_index) const noexcept;

  /// @brief Returns and clears any one-time fallback notice produced by `load()` or `append()`.
  /// @return Notice text, or empty string if none is pending.
  [[nodiscard]] std::string take_notice();

  /// @brief Returns `true` when disk persistence is currently active.
  /// @return Persistence flag.
  [[nodiscard]] bool is_persistent() const noexcept {
    return persistent_;
  }

  /// @brief Returns the configured history file path (empty when disabled).
  /// @return Path reference.
  [[nodiscard]] const std::filesystem::path& path() const noexcept {
    return path_;
  }

private:
  std::filesystem::path path_;
  std::filesystem::path lock_path_;
  std::size_t max_entries_ = kMaxHistoryEntries;
  bool persistent_ = false;
  bool notice_emitted_ = false;
  std::string pending_notice_;
  std::vector<std::string> entries_;

  void disable_with_notice(std::string msg);
  [[nodiscard]] std::expected<int, std::string> lock_companion();
  [[nodiscard]] std::expected<void, std::string> compact_locked();
};

} // namespace tulia::driver::repl

#endif // TULIA_LIB_DRIVER_REPL_HISTORY_HPP
