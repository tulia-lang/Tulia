/// @file
/// @brief Structured REPL declaration table, dependency graph, and ABI summary helpers.

#ifndef TULIA_LIB_DRIVER_REPL_DECLS_HPP
#define TULIA_LIB_DRIVER_REPL_DECLS_HPP

#include "tulia/hir/fwd.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace tulia::driver::repl {

/// @brief Kind of a top-level REPL declaration.
enum class DeclKind : std::uint8_t {
  Fun,       ///< Function or outside method (`fun f(...)` / `fun T.m(...)`).
  Struct,    ///< Struct declaration (`struct S { ... }`).
  Enum,      ///< Enum declaration (`enum E { ... }`).
  Interface, ///< Interface declaration (`interface I { ... }`).
  TypeAlias, ///< Type alias (`type A = ...;`).
  Const,     ///< Compile-time constant (`const C = ...;`).
};

/// @brief ABI and semantic effect summary of a non-generic REPL function.
///
/// Two definitions with identical source signatures still have different ABIs or call-site rules
/// whenever any of these flags change (e.g. hidden `Region*`, `$coro` entry, or `op ==` wait
/// check).
struct FnAbiSummary {
  std::string signature;               ///< Canonical parameter and return type signature.
  bool allocates = false;              ///< Receives implicit active `Region*`.
  bool is_suspending = false;          ///< May suspend its coroutine.
  bool waits = false;                  ///< Waits on some path (`S0068` in `op ==` / `hash`).
  bool has_loop = false;               ///< Contains a loop (`$coro` copy).
  bool hides_region = false;           ///< Return value may hide a region allocation.
  bool hides_one_coroutine = false;    ///< Return value may hide a single-coroutine value.
  bool hides_destructor = false;       ///< Return value may hide a destructor using references.
  std::uint64_t no_capture_params = 0; ///< Bitmask of non-escaping pointer parameters.

  /// @brief Structural equality across signature and all semantic/ABI flags.
  /// @return `true` when both summaries have identical signatures and flags.
  bool operator==(const FnAbiSummary&) const = default;
};

/// @brief One top-level declaration accumulated in a REPL session.
struct ReplDecl {
  std::string name;                    ///< Primary name (`area`, `Point`, `Point.norm`, `LIMIT`).
  DeclKind kind = DeclKind::Fun;       ///< Declaration category.
  std::string source;                  ///< Source text of the declaration.
  bool is_generic = false;             ///< `true` when the declaration has type parameters.
  bool valid = true;                   ///< `false` while invalidated by a changed dependency.
  std::string invalid_reason;          ///< Diagnostic summary explaining why `valid == false`.
  std::optional<FnAbiSummary> summary; ///< ABI/semantic summary for non-generic functions.
  std::set<std::string> deps;          ///< Direct identifier references found in `source`.
};

/// @brief Parses @p src to extract top-level declaration metadata (name, kind, generics, deps).
/// @param src Trimmed declaration source snippet.
/// @return Parsed ReplDecl metadata on success, or `std::nullopt` if @p src does not parse to a
///         single named declaration.
[[nodiscard]] std::optional<ReplDecl> inspect_repl_decl(std::string_view src);

/// @brief One import of a session.
struct ReplImport {
  std::string source; ///< The whole declaration.
  std::string path;   ///< Its path, which is the canonical name of the module.
  std::string name;   ///< The name that the module has in the session.
};

/// @brief Takes import lines apart.
/// @param src One or more imports without a mistake.
/// @return The imports, in order.
[[nodiscard]] std::vector<ReplImport> inspect_repl_imports(std::string_view src);

/// @brief Extracts a FnAbiSummary for function @p name from a lowered HIR module.
/// @param mod Lowered HIR module.
/// @param name Canonical function name (e.g. `"area"` or `"Point.norm"`).
/// @return Extracted summary, or `std::nullopt` if @p name is not present (e.g. generic).
[[nodiscard]] std::optional<FnAbiSummary> extract_fn_summary(const hir::HirModule& mod,
                                                             std::string_view name);

/// @brief Computes indices of all declarations in @p decls that transitively depend on @p roots.
/// @param decls Current declaration table.
/// @param roots Set of changed or removed declaration names.
/// @return Indices into @p decls in declaration order, excluding declarations in @p roots itself.
[[nodiscard]] std::vector<std::size_t> transitive_dependents(const std::vector<ReplDecl>& decls,
                                                             const std::set<std::string>& roots);

/// @brief Returns `true` if @p type_str mentions any identifier in @p names as a whole token.
/// @param type_str Canonical type spelling (e.g. `std/collections.Vec![A]`).
/// @param names Set of invalidated type names.
/// @return `true` when @p type_str references at least one name in @p names.
[[nodiscard]] bool type_mentions_any(std::string_view type_str, const std::set<std::string>& names);

/// @brief Parses comma-separated target names for the forget command (e.g. `a, b` or `Point.area`).
/// @param arg Raw argument string.
/// @return List of trimmed names, or an error message if empty or malformed.
[[nodiscard]] std::expected<std::vector<std::string>, std::string>
parse_forget_names(std::string_view arg);

} // namespace tulia::driver::repl

#endif // TULIA_LIB_DRIVER_REPL_DECLS_HPP
