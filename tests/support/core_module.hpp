/// @file
/// @brief Analysis of test programs that need `std.core`, as all programs do.

#ifndef TULIA_TESTS_SUPPORT_CORE_MODULE_HPP
#define TULIA_TESTS_SUPPORT_CORE_MODULE_HPP

#include "tulia/ast/declarations.hpp"
#include "tulia/diag/diagnostic.hpp"
#include "tulia/hir/module.hpp"
#include "tulia/support/target_features.hpp"

#include <string_view>

/// @brief Analyzes a program as the compiler does, with `std.core` beside it.
/// @param name Name of the module.
/// @param program Parsed source, without imports.
/// @param diag Receives the errors.
/// @param target What it is compiled for.
/// @return Typed module.
[[nodiscard]] tulia::hir::HirModule analyze_with_core(
    std::string_view name, const tulia::ast::Program& program, tulia::diag::DiagnosticEngine& diag,
    const tulia::support::TargetInfo& target = tulia::support::default_host_target_info());

#endif // TULIA_TESTS_SUPPORT_CORE_MODULE_HPP
