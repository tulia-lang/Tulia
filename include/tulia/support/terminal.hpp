/// @file
/// @brief Shared terminal capability and color detection helpers.

#ifndef TULIA_SUPPORT_TERMINAL_HPP
#define TULIA_SUPPORT_TERMINAL_HPP

#include <optional>
#include <string_view>

namespace tulia::support {

/// @brief Returns `true` when file descriptor @p fd refers to an interactive terminal.
/// @param fd POSIX file descriptor to test.
/// @return `true` if `isatty(fd)` succeeds, `false` otherwise.
[[nodiscard]] bool is_terminal_fd(int fd) noexcept;

/// @brief Returns `true` when terminal type @p term disables terminal capabilities (`"dumb"`).
/// @param term Value of the `TERM` environment variable (empty when unset).
/// @return `true` if @p term equals `"dumb"`.
[[nodiscard]] bool is_dumb_term(std::string_view term) noexcept;

/// @brief Returns `true` when the current process environment sets `TERM=dumb`.
/// @return `true` if `TERM` is set to `"dumb"`.
[[nodiscard]] bool is_dumb_term() noexcept;

/// @brief Computes whether ANSI color output should be enabled for the given terminal state.
///
/// Follows the `NO_COLOR` specification (`https://no-color.org/`): any non-empty `NO_COLOR` value
/// disables color, `TERM=dumb` disables color, and otherwise color follows @p is_tty.
/// @param is_tty Whether the output stream is attached to a terminal.
/// @param no_color Value of `NO_COLOR`, or `std::nullopt` when unset.
/// @param term Value of `TERM`, or `std::nullopt` when unset.
/// @return `true` when ANSI color escapes should be emitted.
[[nodiscard]] bool should_use_color(bool is_tty, std::optional<std::string_view> no_color,
                                    std::optional<std::string_view> term) noexcept;

/// @brief Computes whether ANSI color output should be enabled for file descriptor @p fd.
/// @param fd POSIX output file descriptor.
/// @return `true` when ANSI color escapes should be emitted to @p fd.
[[nodiscard]] bool should_use_color(int fd) noexcept;

/// @brief Computes whether the interactive REPL should enter full-screen alternate-screen mode.
/// @param is_in_tty Whether standard input is a terminal.
/// @param is_out_tty Whether standard output is a terminal.
/// @param plain_flag Whether `--plain` was explicitly passed.
/// @param term Value of `TERM`, or `std::nullopt` when unset.
/// @return `true` when full-screen mode should be used, `false` for plain line mode.
[[nodiscard]] bool should_use_fullscreen(bool is_in_tty, bool is_out_tty, bool plain_flag,
                                         std::optional<std::string_view> term) noexcept;

} // namespace tulia::support

#endif // TULIA_SUPPORT_TERMINAL_HPP
