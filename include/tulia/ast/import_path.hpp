/// @file
/// @brief Rules for the quoted path of an `import`, shared by all who read one.

#ifndef TULIA_AST_IMPORT_PATH_HPP
#define TULIA_AST_IMPORT_PATH_HPP

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tulia::ast {

/// First segment of the paths that name modules of the importing package itself.
inline constexpr std::string_view kSelfPackage = "@self";

/// @brief What is wrong with an import path.
struct ImportPathProblem {
  std::string message; ///< The mistake.
  std::string hint;    ///< How to repair it.
};

/// @brief Tells whether a character may stand in the full name of a declaration, which is an import
///        path, a `.`, and a name, as in `std/collections.Vec`.
///
/// Those that may not also separate the parts of a printed type, so that the longest run of others
/// in `*mut std/collections.Vec![i64]` is the whole name of a declaration.
/// @param c Any byte.
/// @return `false` for white space, control characters, and most punctuation.
[[nodiscard]] bool is_import_path_char(char c) noexcept;

/// @brief The full name of a declaration, taken apart.
struct FullName {
  std::string_view module;      ///< Such as `std/collections`; empty for the program's own.
  std::string_view declaration; ///< Such as `Vec`.
};

/// @brief Finds the names in a printed type.
/// @param type Such as `*mut std/collections.Vec![Point]`.
/// @return Each name in it, in order; those of built-in types and words such as `mut` too.
[[nodiscard]] std::vector<FullName> full_names_in(std::string_view type);

/// @brief Checks the form of an import path; whether the module exists is not looked at.
/// @param path Text of the string literal, after its escapes were decoded.
/// @return The first mistake, or nothing when the form is right.
[[nodiscard]] std::optional<ImportPathProblem> find_import_path_problem(std::string_view path);

/// @brief Returns the name that an import without `as` gives to its module.
/// @param path A path of the right form.
/// @return The part after the last `/`, which need not be an identifier.
[[nodiscard]] std::string_view last_import_segment(std::string_view path) noexcept;

/// @brief Returns the package that a module path belongs to.
/// @param path A path of the right form.
/// @return The first segment, or the first two of a scoped package such as `@acme/my-http`.
[[nodiscard]] std::string_view package_of_import(std::string_view path) noexcept;

/// @brief Names the module that an import means.
/// @param path Path as written. `@self` stands for the package of the importing file.
/// @param importer Canonical name of the importing module; empty for the program's own files.
/// @return Canonical name: inside the package `acme`, `@self/hash` is `acme/hash`, so that a
/// package
///         reaches its own modules and never those of the program that uses it.
[[nodiscard]] std::string canonical_import(std::string_view path, std::string_view importer);

} // namespace tulia::ast

#endif // TULIA_AST_IMPORT_PATH_HPP
