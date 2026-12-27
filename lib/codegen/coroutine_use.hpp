/// @file
/// @brief Decides whether a test needs the scheduler. uses_coroutines() says it for a program.
#ifndef TULIA_LIB_CODEGEN_COROUTINE_USE_HPP
#define TULIA_LIB_CODEGEN_COROUTINE_USE_HPP

#include "tulia/hir/module.hpp"

namespace tulia::codegen {

/// @brief Tells whether a function, or one that it calls directly or through others, uses
///        coroutines or waits.
/// @param hir The module that holds the functions.
/// @param root The function to start from.
/// @return `true` when one does.
[[nodiscard]] bool function_uses_coroutines(const hir::HirModule& hir,
                                            const hir::HirFunction& root);

} // namespace tulia::codegen

#endif // TULIA_LIB_CODEGEN_COROUTINE_USE_HPP
