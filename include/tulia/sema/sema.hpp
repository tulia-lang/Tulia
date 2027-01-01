/// @file
/// @brief Two-pass semantic analyzer: Pass 1 symbol indexer and Pass 2 Typed HIR lowering.

#ifndef TULIA_SEMA_SEMA_HPP
#define TULIA_SEMA_SEMA_HPP

#include "tulia/ast/fwd.hpp"
#include "tulia/diag/diagnostic.hpp"
#include "tulia/hir/fwd.hpp"
#include "tulia/support/target_features.hpp"

#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace tulia::support {
class Logger;
} // namespace tulia::support

/// @brief Name resolution, type checking, monomorphization, ownership, region, and HIR lowering.
namespace tulia::sema {

/// @brief Cached body-derived semantic effects for one non-generic foreign function.
struct ForeignFnSummary {
  bool allocates = false;           ///< Receives implicit active `Region*`.
  bool is_suspending = false;       ///< May suspend its coroutine.
  bool waits = false;               ///< Waits on some path, not only in unknown functions.
  bool has_loop = false;            ///< The body has a `for`.
  bool hides_region = false;        ///< Return value may hide a region allocation.
  bool hides_one_coroutine = false; ///< Return value may hide a single-coroutine value.
  bool hides_destructor = false;    ///< Return value may hide a destructor that uses references.
  /// Bit `i` is set when pointer parameter `i` is proven never to escape the call.
  std::uint64_t no_capture_params = 0;
};

/// @brief Parsed AST files of an imported module.
struct ImportedModule {
  std::string canonical_name; ///< Full slash-separated module name (e.g. `"@self/math"`).
  std::vector<const ast::Program*> programs; ///< Parsed AST programs of the imported module.
  /// Names written in the module's `*_test.tul` files when they are not compiled, so that what only
  /// tests use does not count as unused.
  std::vector<std::string> test_names;
  bool is_foreign = false; ///< `true` for `std` and external packages (not `tulia test std`).
  bool need_bodies =
      true; ///< `false` to skip lowering/checking concrete bodies using `cached_summary`.
  /// Optional cached summary for non-generic functions of this foreign module.
  const std::unordered_map<std::string, ForeignFnSummary>* cached_summary = nullptr;
};

/// @brief Descriptor of an existing persistent REPL session variable visible to the current line.
struct ReplExternalVar {
  std::string name;                  ///< User variable name.
  std::string type_alias;            ///< Synthetic type alias in the wrapper (e.g. `__repl_ty_0`).
  std::string external_symbol;       ///< Session storage symbol (e.g. `__repl_var_0`).
  std::string external_alive_symbol; ///< Session 1-byte alive flag symbol (e.g. `__repl_alive_0`).
  bool is_const = false;             ///< `true` for `const`, `false` for `var`.
  bool moved = false;                ///< `true` if moved out on an earlier line.
};

/// @brief Optional REPL session context passed into SemanticAnalyzer.
struct ReplSemaContext {
  std::string line_fn_name;                   ///< Wrapper function name for the user's line.
  std::vector<ReplExternalVar> existing_vars; ///< Active (unshadowed) session variables.
  std::size_t next_slot_id = 0;               ///< Next slot index for new top-level bindings.
  /// Identifiers that stand for modules in the types of `existing_vars`, by identifier. A canonical
  /// name such as `std/collections` or `@self` cannot be written in a type.
  std::map<std::string, std::string, std::less<>> module_names;
};

/// @brief Two-pass frontend analyzer turning one or more parsed AST Programs (all `.tul` files in a
///        module) into a verified Typed hir::HirModule.
class SemanticAnalyzer {
public:
  /// @brief Constructs a semantic analyzer bound to a diagnostic engine and optional logger.
  /// @param diag Diagnostic engine receiving `S0001..` semantic diagnostics.
  /// @param logger Optional logger for `Sema` and `Hir` phase timings and traces.
  /// @param target Target architecture and compile-time enabled CPU features.
  explicit SemanticAnalyzer(
      diag::DiagnosticEngine& diag, support::Logger* logger = nullptr,
      support::TargetInfo target = support::default_host_target_info()) noexcept;

  /// @brief Analyzes a single-file Program into a Typed HirModule.
  /// @param module_name Canonical module name.
  /// @param program Parsed AST Program.
  /// @return Lowered Typed HirModule (check `diag.has_errors()` for validity).
  [[nodiscard]] hir::HirModule analyze(std::string_view module_name, const ast::Program& program);

  /// @brief Analyzes a multi-file module (Directory = Module) with order-independent Pass 1
  /// indexing.
  /// @param module_name Canonical module name.
  /// @param programs All parsed AST Programs belonging to this module.
  /// @return Lowered Typed HirModule.
  [[nodiscard]] hir::HirModule analyze_module(std::string_view module_name,
                                              std::span<const ast::Program* const> programs);

  /// @brief Analyzes a multi-file module together with resolved imported modules.
  /// @param module_name Canonical module name.
  /// @param programs All parsed AST Programs belonging to this module.
  /// @param imports Resolved imported modules visible via their local alias or canonical name.
  /// @param names_elsewhere Names, in order, that other programs of the folder or its tests write:
  ///        what only they use is not reported as unused.
  /// @param repl_ctx Optional REPL session context for persistent variables and warning scoping.
  /// @return Lowered Typed HirModule.
  [[nodiscard]] hir::HirModule
  analyze_with_imports(std::string_view module_name, std::span<const ast::Program* const> programs,
                       std::span<const ImportedModule> imports,
                       std::span<const std::string> names_elsewhere = {},
                       ReplSemaContext* repl_ctx = nullptr);

private:
  diag::DiagnosticEngine& diag_;
  support::Logger* logger_;
  support::TargetInfo target_;
};

} // namespace tulia::sema

#endif // TULIA_SEMA_SEMA_HPP
