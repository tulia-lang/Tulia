/// @file
/// @brief Implementation of `@name arguments;` REPL command parsing, typo hints, and `:` migration.

#include "repl_commands.hpp"

#include "tulia/support/format.hpp"
#include "tulia/support/spelling.hpp"

#include <array>
#include <cctype>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace tulia::driver::repl {

namespace {

struct CommandSpec {
  std::string_view name;
  CommandKind kind;
  bool takes_arg;
  bool optional_arg;
  bool is_code_arg;
  bool is_path_arg;
};

constexpr std::array<CommandSpec, 15> kCommandSpecs{{
    {"help", CommandKind::Help, false, false, false, false},
    {"quit", CommandKind::Quit, false, false, false, false},
    {"vars", CommandKind::Vars, false, false, false, false},
    {"type", CommandKind::Type, true, false, true, false},
    {"ast", CommandKind::Ast, true, false, true, false},
    {"hir", CommandKind::Hir, true, false, true, false},
    {"ir", CommandKind::Ir, true, false, true, false},
    {"load", CommandKind::Load, true, false, false, true},
    {"save", CommandKind::Save, true, false, false, true},
    {"save!", CommandKind::SaveForce, true, false, false, true},
    {"reset", CommandKind::Reset, false, false, false, false},
    {"reload", CommandKind::Reload, false, false, false, false},
    {"forget", CommandKind::Forget, true, false, false, false},
    {"tasks", CommandKind::Tasks, true, true, false, false},
    {"cancel", CommandKind::Cancel, true, false, false, false},
}};

/// @brief Trims leading and trailing ASCII whitespace.
/// @param sv Input view.
/// @return Trimmed view.
std::string_view trim_ws(std::string_view sv) noexcept {
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0)
    sv.remove_prefix(1);
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0)
    sv.remove_suffix(1);
  return sv;
}

/// @brief Finds the index of the next top-level `;` outside strings, chars, and nested delimiters.
/// @param sv Source slice to scan.
/// @return Index of `;`, or `std::string_view::npos` when none is found.
std::size_t find_top_level_semicolon(std::string_view sv) noexcept {
  int brace = 0;
  int paren = 0;
  int bracket = 0;
  bool in_str = false;
  bool in_char = false;
  for (std::size_t i = 0; i < sv.size(); ++i) {
    const char c = sv[i];
    if (in_str) {
      if (c == '\\' && i + 1 < sv.size()) {
        ++i;
      } else if (c == '"') {
        in_str = false;
      }
      continue;
    }
    if (in_char) {
      if (c == '\\' && i + 1 < sv.size()) {
        ++i;
      } else if (c == '\'') {
        in_char = false;
      }
      continue;
    }
    if (c == '"') {
      in_str = true;
    } else if (c == '\'') {
      in_char = true;
    } else if (c == '{') {
      ++brace;
    } else if (c == '}') {
      if (brace > 0)
        --brace;
    } else if (c == '(') {
      ++paren;
    } else if (c == ')') {
      if (paren > 0)
        --paren;
    } else if (c == '[') {
      ++bracket;
    } else if (c == ']') {
      if (bracket > 0)
        --bracket;
    } else if (c == ';' && brace == 0 && paren == 0 && bracket == 0) {
      return i;
    }
  }
  return std::string_view::npos;
}

/// @brief Unquotes an optional double-quoted path argument for `@load` / `@save`.
/// @param raw Trimmed argument text.
/// @param cmd_name Command name without `@` (used in error messages).
/// @return Unquoted path, or an error if quotes are malformed.
std::expected<std::string, std::string> parse_path_arg(std::string_view raw,
                                                       std::string_view cmd_name) {
  if (raw.empty())
    return std::unexpected(support::format("'@{}' requires a file path", cmd_name));
  if (raw.front() == '"') {
    if (raw.size() < 2 || raw.back() != '"')
      return std::unexpected(support::format("unclosed quote in '@{}' path", cmd_name));
    std::string out;
    out.reserve(raw.size() - 2);
    for (std::size_t i = 1; i + 1 < raw.size(); ++i) {
      if (raw[i] == '\\' && i + 2 < raw.size()) {
        out.push_back(raw[++i]);
      } else {
        out.push_back(raw[i]);
      }
    }
    if (out.empty())
      return std::unexpected(support::format("'@{}' path cannot be empty", cmd_name));
    return out;
  }
  for (const char c : raw) {
    if (std::isspace(static_cast<unsigned char>(c)) != 0) {
      return std::unexpected(support::format(
          "unexpected extra arguments to '@{}' (quote paths containing spaces)", cmd_name));
    }
  }
  return std::string(raw);
}

} // namespace

std::optional<std::string> legacy_colon_hint(std::string_view trimmed) {
  if (!trimmed.starts_with(':'))
    return std::nullopt;
  const std::string_view rest = trimmed.substr(1);
  std::size_t end = 0;
  while (end < rest.size() && (std::isalpha(static_cast<unsigned char>(rest[end])) != 0))
    ++end;
  const std::string_view word = rest.substr(0, end);
  const std::string_view after = trim_ws(rest.substr(end));

  // `:label for ...`, `:label { ... }`, `:label if ...`, `:label match ...` are Tulia labels.
  if (!after.empty() &&
      (after.starts_with("for") || after.starts_with('{') || after.starts_with("if") ||
       after.starts_with("match") || after.starts_with("region"))) {
    return std::nullopt;
  }

  struct LegacyEntry {
    std::string_view old_name;
    std::string_view new_name;
    bool bare_only;
  };

  constexpr std::array<LegacyEntry, 10> kLegacy{{
      {"help", "@help", true},
      {"h", "@help", true},
      {"quit", "@quit", true},
      {"q", "@quit", true},
      {"reset", "@reset", true},
      {"type", "@type", false},
      {"ast", "@ast", false},
      {"hir", "@hir", false},
      {"ir", "@ir", false},
      {"load", "@load", false},
  }};
  for (const auto& entry : kLegacy) {
    if (word == entry.old_name && (!entry.bare_only || after.empty())) {
      return support::format("REPL commands now start with '@'; use '{}' instead of ':{}'",
                             entry.new_name, entry.old_name);
    }
  }
  return std::nullopt;
}

std::expected<ParsedLine, std::string> parse_repl_line(std::string_view input) {
  ParsedLine result;
  std::string_view rest = trim_ws(input);

  while (rest.size() >= 2 && rest.front() == '@' &&
         std::isalpha(static_cast<unsigned char>(rest[1])) != 0) {
    // Extract command name.
    std::size_t name_end = 1;
    while (
        name_end < rest.size() &&
        (std::isalnum(static_cast<unsigned char>(rest[name_end])) != 0 || rest[name_end] == '_')) {
      ++name_end;
    }
    if (name_end < rest.size() && rest[name_end] == '!' && rest.substr(1, name_end - 1) == "save")
      ++name_end;
    const std::string_view name = rest.substr(1, name_end - 1);
    if (name_end < rest.size() && rest[name_end] == '(')
      return std::unexpected(support::format("REPL command '@{}' does not take parentheses", name));

    const CommandSpec* spec = nullptr;
    for (const auto& s : kCommandSpecs) {
      if (s.name == name) {
        spec = &s;
        break;
      }
    }
    if (spec == nullptr) {
      support::Closest near(name);
      for (const auto& s : kCommandSpecs)
        near.offer(s.name);
      std::string msg = support::format("unknown REPL command '@{}'", name);
      if (!near.best().empty())
        msg += support::format("; did you mean '@{}'?", near.best());
      else
        msg += " (try @help)";
      return std::unexpected(std::move(msg));
    }

    const std::string_view after_name = rest.substr(name_end);
    const std::size_t semi = find_top_level_semicolon(after_name);
    const std::string_view raw_arg =
        trim_ws(semi == std::string_view::npos ? after_name : after_name.substr(0, semi));

    ParsedCommand cmd{.kind = spec->kind, .name = std::string(name), .arg = {}};
    if (!spec->takes_arg) {
      if (!raw_arg.empty())
        return std::unexpected(
            support::format("'@{}' takes no arguments (use ';' to chain another statement)", name));
    } else if (spec->is_path_arg) {
      auto path = parse_path_arg(raw_arg, name);
      if (!path)
        return std::unexpected(path.error());
      cmd.arg = std::move(*path);
    } else {
      if (raw_arg.empty() && !spec->optional_arg)
        return std::unexpected(support::format("'@{}' requires an argument", name));
      cmd.arg = std::string(raw_arg);
    }

    result.commands.push_back(std::move(cmd));
    if (semi == std::string_view::npos) {
      rest = {};
      break;
    }
    rest = trim_ws(after_name.substr(semi + 1));
  }

  result.trailing_code = std::string(rest);
  return result;
}

std::string_view repl_help_text() noexcept {
  return "REPL commands (start of line, optional trailing ';'):\n"
         "  @help             Show this help\n"
         "  @vars             List live session variables and their types\n"
         "  @type <expr>      Print inferred type of <expr> without running it\n"
         "  @ast <code>       Print parsed AST\n"
         "  @hir <code>       Print typed HIR\n"
         "  @ir <code>        Print LLVM IR\n"
         "  @load <file.tul>  Load declarations and statements from file\n"
         "  @save[!] <file>   Save reloadable .tul script or .txt transcript (! overwrites)\n"
         "  @tasks [id]       List live background tasks or inspect task <id>\n"
         "  @cancel <id>      Cancel live background task <id>\n"
         "  @forget <a, b>    Remove variables, functions, or types (running destructors)\n"
         "  @reload           Use the modules as they are on disk now, and keep the rest\n"
         "  @reset            Drop variables, clear definitions, and restart session\n"
         "  @quit | exit      Exit the REPL (Ctrl-D also exits)\n";
}

} // namespace tulia::driver::repl
