/// @file
/// @brief Lowering of literal expressions (numbers, strings, arrays, tuples, structs, closures).

#ifndef TULIA_LIB_SEMA_LITERALS_HPP
#define TULIA_LIB_SEMA_LITERALS_HPP

#include "tulia/ast/fwd.hpp"
#include "tulia/hir/fwd.hpp"
#include "tulia/hir/types.hpp"
#include "tulia/source/source_buffer.hpp"

#include <memory>

namespace tulia::ast {
struct IntLitExpr;
struct FloatLitExpr;
struct CharLitExpr;
struct StringLitExpr;
struct FormatStringExpr;
struct StructLitExpr;
struct ArrayLitExpr;
struct TupleLitExpr;
struct ClosureExpr;
} // namespace tulia::ast

namespace tulia::sema {

using namespace tulia::hir;

class ModuleAnalyzer;

/// @brief Lowers AST literal and closure expressions to typed HIR.
class Literals {
public:
  /// @brief Constructs the literal lowering helper.
  /// @param analyzer Owning module analyzer.
  explicit Literals(ModuleAnalyzer& analyzer) : a_(analyzer) {}

  /// @brief Lowers an integer literal, which takes the expected number type.
  /// @param e Input parameter.
  /// @param expected Input parameter.
  /// @param span Input parameter.
  /// @return Computed result.
  std::unique_ptr<HirExpr> lower_int_lit(const ast::IntLitExpr& e, TypeId expected,
                                         source::SourceSpan span);

  /// @brief Lowers a float literal, which takes the expected float type.
  /// @param e Input parameter.
  /// @param expected Input parameter.
  /// @param span Input parameter.
  /// @return Computed result.
  std::unique_ptr<HirExpr> lower_float_lit(const ast::FloatLitExpr& e, TypeId expected,
                                           source::SourceSpan span);

  /// @brief Lowers a text or byte string literal.
  /// @param e Input parameter.
  /// @param span Input parameter.
  /// @return Computed result.
  std::unique_ptr<HirExpr> lower_string_lit(const ast::StringLitExpr& e, source::SourceSpan span);

  /// @brief Lowers `f"..."`, which builds a `String`.
  /// @param e Input parameter.
  /// @param span Input parameter.
  /// @return Computed result.
  std::unique_ptr<HirExpr> lower_format_string(const ast::FormatStringExpr& e,
                                               source::SourceSpan span);

  /// @brief Lowers `[a, b]` and `[value; length]`.
  /// @param e Input parameter.
  /// @param expected Input parameter.
  /// @param span Input parameter.
  /// @return Computed result.
  std::unique_ptr<HirExpr> lower_array_lit(const ast::ArrayLitExpr& e, TypeId expected,
                                           source::SourceSpan span);

  /// @brief Lowers `(a, b)`.
  /// @param e Input parameter.
  /// @param expected Input parameter.
  /// @param span Input parameter.
  /// @return Computed result.
  std::unique_ptr<HirExpr> lower_tuple_lit(const ast::TupleLitExpr& e, TypeId expected,
                                           source::SourceSpan span);

  /// @brief `lower_struct_lit`.
  /// @param sl Input parameter.
  /// @param expected Input parameter.
  /// @param span Input parameter.
  /// @return Computed result.
  std::unique_ptr<HirExpr> lower_struct_lit(const ast::StructLitExpr& sl, TypeId expected,
                                            source::SourceSpan span);

private:
  ModuleAnalyzer& a_;
};

} // namespace tulia::sema

#endif // TULIA_LIB_SEMA_LITERALS_HPP
