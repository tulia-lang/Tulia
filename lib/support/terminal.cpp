/// @file
/// @brief Implementation of shared terminal capability and color detection helpers.

#include "tulia/support/terminal.hpp"

#include <cstdlib>
#include <unistd.h>

namespace tulia::support {

namespace {

/// @brief Reads an optional environment variable without allocating.
/// @param name Environment variable name.
/// @return Variable value view, or `std::nullopt` when unset.
std::optional<std::string_view> get_env(const char* name) noexcept {
  const char* val = std::getenv(name);
  if (val == nullptr)
    return std::nullopt;
  return std::string_view(val);
}

} // namespace

bool is_terminal_fd(int fd) noexcept {
  return fd >= 0 && ::isatty(fd) != 0;
}

bool is_dumb_term(std::string_view term) noexcept {
  return term == "dumb";
}

bool is_dumb_term() noexcept {
  const auto term = get_env("TERM");
  return term.has_value() && is_dumb_term(*term);
}

bool should_use_color(bool is_tty, std::optional<std::string_view> no_color,
                      std::optional<std::string_view> term) noexcept {
  if (no_color.has_value() && !no_color->empty())
    return false;
  if (term.has_value() && is_dumb_term(*term))
    return false;
  return is_tty;
}

bool should_use_color(int fd) noexcept {
  return should_use_color(is_terminal_fd(fd), get_env("NO_COLOR"), get_env("TERM"));
}

bool should_use_fullscreen(bool is_in_tty, bool is_out_tty, bool plain_flag,
                           std::optional<std::string_view> term) noexcept {
  if (plain_flag || !is_in_tty || !is_out_tty)
    return false;
  if (term.has_value() && is_dumb_term(*term))
    return false;
  return true;
}

} // namespace tulia::support
