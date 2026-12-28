/// @file
/// @brief Unified memoized `Send` check shared by bound checking and borrow checking.

#ifndef TULIA_LIB_SEMA_SEND_CHECK_HPP
#define TULIA_LIB_SEMA_SEND_CHECK_HPP

#include "tulia/hir/module.hpp"
#include "tulia/hir/types.hpp"

#include <map>
#include <span>
#include <string>
#include <utility>

namespace tulia::sema {

/// @brief Memoization cache for `non_send_part()` across repeated queries on one module.
///
/// Entries are cached only when the result did not depend on an active recursive cycle or a
/// `TypeParamType`, so one cache stays valid across all functions in a module.
struct SendCheckCache {
  /// Cache for strict `is_send` queries (`allow_loan_tracked_opaque == false`).
  std::map<std::pair<hir::TypeId, bool>, std::string> strict_memo;
  /// Cache for loan-tracked queries (`allow_loan_tracked_opaque == true`).
  std::map<std::pair<hir::TypeId, bool>, std::string> loan_tracked_memo;
};

/// @brief Finds the first non-`Send` part of @p type, or returns an empty string if @p type is
///        `Send`.
/// @param mod HIR module owning the type table and nominal declarations.
/// @param type Type to inspect.
/// @param send_type_params Type parameters currently known to satisfy `Send`.
/// @param cache Memoization cache for this module.
/// @param allow_loan_tracked_opaque When `true`, plain `FunctionType` and `AnyType` at value level
///        are deferred to flow-sensitive loan tracking in `BorrowPass::check_one_coroutine`;
///        inside `Chan![T]`, `Task![T]`, and strict queries they are always non-`Send`.
/// @return Name of the first non-`Send` part, or empty string when @p type is `Send`.
[[nodiscard]] std::string non_send_part(const hir::HirModule& mod, hir::TypeId type,
                                        std::span<const hir::TypeId> send_type_params,
                                        SendCheckCache& cache,
                                        bool allow_loan_tracked_opaque = false);

/// @brief Returns whether @p type satisfies `Send` under the given `send_type_params`.
/// @param mod HIR module owning the type table and nominal declarations.
/// @param type Type to inspect.
/// @param send_type_params Type parameters currently known to satisfy `Send`.
/// @param cache Memoization cache for this module.
/// @return `true` when @p type is `Send`.
[[nodiscard]] inline bool is_send_type(const hir::HirModule& mod, hir::TypeId type,
                                       std::span<const hir::TypeId> send_type_params,
                                       SendCheckCache& cache) {
  return non_send_part(mod, type, send_type_params, cache, false).empty();
}

} // namespace tulia::sema

#endif // TULIA_LIB_SEMA_SEND_CHECK_HPP
