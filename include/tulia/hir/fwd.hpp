/// @file
/// @brief Forward declarations and basic aliases for HIR node types.

#ifndef TULIA_HIR_FWD_HPP
#define TULIA_HIR_FWD_HPP

#include "tulia/bigint/bigint.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <variant>

namespace tulia::hir {

struct HirExpr;
struct HirStmt;
struct HirBlock;
struct HirLocal;
struct HirStructField;
struct HirStruct;
struct HirEnumVariant;
struct HirEnum;
struct HirInterfaceMethod;
struct HirInterface;
struct HirConst;
struct HirFunction;
struct HirModule;

/// @brief Compact local variable identifier within a single HirFunction.
using LocalId = std::uint32_t;

/// @brief Sentinel invalid LocalId value.
inline constexpr LocalId kInvalidLocalId = UINT32_MAX;

/// @brief Compile-time evaluated constant value stored on `const` declarations and folded literals.
using ConstValue = std::variant<std::monostate, BigInt, double, bool, std::uint32_t, std::string>;

} // namespace tulia::hir

// Doxygen does not know the template of the standard library.
/// @cond
template <> struct std::default_delete<tulia::hir::HirExpr> {
  void operator()(const tulia::hir::HirExpr* p) const noexcept;
};

template <> struct std::default_delete<tulia::hir::HirStmt> {
  void operator()(const tulia::hir::HirStmt* p) const noexcept;
};

template <> struct std::default_delete<tulia::hir::HirBlock> {
  void operator()(const tulia::hir::HirBlock* p) const noexcept;
};

/// @endcond

#endif // TULIA_HIR_FWD_HPP
