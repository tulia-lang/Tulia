/// @file
/// @brief Ownership pass over finished HIR: moves, implicit clones, diagnostics.

#ifndef TULIA_SEMA_OWNERSHIP_HPP
#define TULIA_SEMA_OWNERSHIP_HPP

#include "tulia/diag/diagnostic.hpp"
#include "tulia/hir/fwd.hpp"

namespace tulia::sema {

/// @brief Resolves who owns every value in @p mod.
///
/// Rules, for values whose type needs destruction:
/// - Returning or yielding a local moves it, also from inside a returned or yielded variant,
///   struct, tuple, or array literal.
/// - Any other by-value use of a local needs an explicit `move` (`S0023`).
/// - Numbers (`bigint`, `bigrat`, `bigfloat`) and shared handles (`Chan` and function values) are
///   duplicated instead.
/// - Values reached through a field, element, pointer, or borrowed binding cannot be moved out
///   (`S0024`), and cannot be boxed in `Any` (`S0025`).
/// - A binding must not be used after it may have been moved (`S0012`).
///
/// On return, `HirLocal::needs_drop` is set on exactly the bindings that own their value,
/// `HirLocalRef::is_move` marks every implicit move, and implicit duplicates are wrapped in
/// `$tulia_clone` calls.
/// @param mod Lowered module to check and annotate in place.
/// @param diag Sink for ownership errors; each one is reported once.
void check_ownership(hir::HirModule& mod, diag::DiagnosticEngine& diag);

} // namespace tulia::sema

#endif // TULIA_SEMA_OWNERSHIP_HPP
