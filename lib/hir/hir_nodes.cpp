/// @file
/// @brief Out-of-line `std::default_delete` definitions for HIR node types.

#include "tulia/hir/expressions.hpp"
#include "tulia/hir/statements.hpp"

// Doxygen does not know the template of the standard library.
/// @cond
void std::default_delete<tulia::hir::HirExpr>::operator()(
    const tulia::hir::HirExpr* p) const noexcept {
  delete p;
}

void std::default_delete<tulia::hir::HirStmt>::operator()(
    const tulia::hir::HirStmt* p) const noexcept {
  delete p;
}

void std::default_delete<tulia::hir::HirBlock>::operator()(
    const tulia::hir::HirBlock* p) const noexcept {
  delete p;
}

/// @endcond
