/// @file
/// @brief Checks that HIR keeps the rules of its specification, `docs/hir.md`.

#ifndef TULIA_HIR_VERIFIER_HPP
#define TULIA_HIR_VERIFIER_HPP

#include "tulia/hir/fwd.hpp"

#include <optional>
#include <string>

namespace tulia::hir {

/// @brief Looks for the first rule that a module breaks.
///
/// Semantic analysis is the last stage that may blame the program, so what is found here is a
/// mistake of the compiler. Code generation does not check its input again.
/// @param mod Module for which analysis reported no error.
/// @return Number of the rule, as in `docs/hir.md`, with what breaks it and where, or nothing.
[[nodiscard]] std::optional<std::string> find_broken_rule(const HirModule& mod);

} // namespace tulia::hir

#endif // TULIA_HIR_VERIFIER_HPP
