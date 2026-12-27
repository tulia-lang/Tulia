/// @file
/// @brief Prelude type name recognition for `std.core`.

#ifndef TULIA_AST_PRELUDE_HPP
#define TULIA_AST_PRELUDE_HPP

#include <string_view>

namespace tulia::ast {

/// @brief Tells whether a name of `std.core` is known without an import.
/// @param name Name of a type.
/// @return `true` for `Option`, `Result`, `Ordering`, `FmtBuf`, and `String`.
[[nodiscard]] constexpr bool is_prelude_name(std::string_view name) {
  return name == "Option" || name == "Result" || name == "Ordering" || name == "FmtBuf" ||
         name == "String";
}

} // namespace tulia::ast

#endif // TULIA_AST_PRELUDE_HPP
