/// @file
/// @brief The pages of `docs/errors`, built into the compiler.

#include "tulia/diag/codes.hpp"

#include <algorithm>
#include <array>
#include <ostream>
#include <string>
#include <utility>

namespace tulia::diag {

namespace {

/// @brief The page of one code.
struct ErrorPage {
  std::string_view name; ///< The code that it explains.
  std::string_view text; ///< Markdown, as in `docs/errors`.
};

/// @brief Writes a line of text with links as a terminal can show them.
/// @param line Markdown; `[text](dir/file.md#heading)` becomes `text (file.md)`.
/// @param out Receives the line.
void print_line(std::string_view line, std::ostream& out) {
  // `Vec![i64](3)` looks like a link, but stands between backquotes.
  bool in_code = false;
  std::size_t at = 0;
  while (at < line.size()) {
    const std::size_t middle = line.find("](", at);
    const std::size_t close = line.find(')', std::min(middle, line.size()));
    if (line[at] == '`')
      in_code = !in_code;
    if (line[at] != '[' || in_code || close == std::string_view::npos) {
      ++at;
      continue;
    }
    std::string_view file = line.substr(middle + 2, close - middle - 2);
    file = file.substr(0, file.find('#'));
    file.remove_prefix(file.rfind('/') + 1);
    out << line.substr(0, at) << line.substr(at + 1, middle - at - 1) << " (" << file << ')';
    line.remove_prefix(close + 1);
    at = 0;
  }
  out << line << '\n';
}

/// Sorted by the name of the code; generated when the compiler is built.
constexpr std::array kPages{
// Written by a program.
/// @cond
#include "error_pages.inc"
    /// @endcond
};

/// @brief Prints a page for reading in a terminal.
/// @param rest Markdown.
/// @param out Receives the text.
void print_page(std::string_view rest, std::ostream& out) {
  bool in_block = false;
  while (!rest.empty()) {
    const std::size_t end = std::min(rest.find('\n'), rest.size());
    std::string_view line = rest.substr(0, end);
    rest.remove_prefix(std::min(end + 1, rest.size()));
    if (line.starts_with("```")) {
      in_block = !in_block;
      // "Cause" and "Fix" say whether an example is wrong or right.
      if (line == "```text output")
        out << "Output:\n\n";
      continue;
    }
    if (in_block) {
      out << (line.empty() ? "" : "    ") << line << '\n';
      continue;
    }
    if (line.starts_with('#'))
      line.remove_prefix(line.find(' ') + 1);
    print_line(line, out);
  }
}

} // namespace

std::string_view error_page(std::string_view name) noexcept {
  const auto it = std::ranges::find(kPages, name, &ErrorPage::name);
  return it == kPages.end() ? std::string_view{} : it->text;
}

int explain_codes(std::span<const std::string> names, std::ostream& out, std::ostream& err) {
  int status = 0;
  bool first = true;
  for (std::string name : names) {
    std::ranges::transform(name, name.begin(), [](char c) {
      return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
    });
    const std::string_view page = error_page(name);
    if (page.empty()) {
      err << "error: there is no error code '" << name << "'\n";
      status = 1;
      continue;
    }
    if (!std::exchange(first, false))
      out << '\n';
    print_page(page, out);
  }
  return status;
}

} // namespace tulia::diag
