/// @file
/// @brief Parser and helpers for `@name arguments;` REPL commands and legacy `:` hints.

#ifndef TULIA_LIB_DRIVER_REPL_COMMANDS_HPP
#define TULIA_LIB_DRIVER_REPL_COMMANDS_HPP

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tulia::driver::repl {

/// @brief Recognized `@` REPL commands.
enum class CommandKind {
  Help,
  Quit,
  Vars,
  Type,
  Ast,
  Hir,
  Ir,
  Load,
  Save,
  SaveForce,
  Reset,
  Reload,
  Forget,
  Tasks,
  Cancel,
};

/// @brief One parsed `@name arguments;` command.
struct ParsedCommand {
  CommandKind kind = CommandKind::Help; ///< Command kind.
  std::string name;                     ///< Command name without `@`.
  std::string arg;                      ///< Trimmed argument text (unquoted for `@load`/`@save`).
};

/// @brief Result of splitting a REPL input line into leading `@` commands and optional trailing
///        Tulia code.
struct ParsedLine {
  std::vector<ParsedCommand> commands; ///< Zero or more leading `@` commands.
  std::string trailing_code;           ///< Remaining Tulia code after `;`, or empty.
};

/// @brief Checks whether @p trimmed starts with a legacy bare `:command` that should receive a
///        migration hint (while leaving `:label for ...` untouched).
/// @param trimmed Trimmed input line.
/// @return Migration hint message, or `std::nullopt` if @p trimmed is normal Tulia code.
[[nodiscard]] std::optional<std::string> legacy_colon_hint(std::string_view trimmed);

/// @brief Parses leading `@name arguments;` commands and any chained trailing Tulia code.
///
/// Only inputs starting with `@` followed by an ASCII letter are treated as REPL commands;
/// attributes such as `@[test]` and call options `@(...)` return empty `commands` with the whole
/// input in `trailing_code`.
/// @param input Raw user input.
/// @return Parsed commands plus trailing Tulia code, or an error diagnostic message.
[[nodiscard]] std::expected<ParsedLine, std::string> parse_repl_line(std::string_view input);

/// @brief Returns formatted help text listing all REPL commands.
/// @return Multi-line help text.
[[nodiscard]] std::string_view repl_help_text() noexcept;

} // namespace tulia::driver::repl

#endif // TULIA_LIB_DRIVER_REPL_COMMANDS_HPP
