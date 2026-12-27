/// @file
/// @brief Methods of fixed-width integers: `checked_add`, `wrapping_mul`, and the like, which say
///        what happens when a result does not fit.

#include "integer_methods.hpp"

#include "generics.hpp"

#include "tulia/ast/expressions.hpp"
#include "tulia/diag/codes.hpp"
#include "tulia/hir/expressions.hpp"
#include "tulia/support/format.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>
#include <variant>

namespace tulia::sema {

using namespace tulia::hir;

namespace {

/// @brief One method of every fixed-width integer.
struct IntegerMethod {
  std::string_view name; ///< Name as written.
  std::size_t arity;     ///< Number of arguments besides the receiver.
  bool signed_only;      ///< Whether only signed integers have this method.
  bool exp_u32;          ///< Whether the argument is `u32` rather than `Self`.
};

constexpr std::array<IntegerMethod, 21> kMethods{{
    {"checked_add", 1, false, false},
    {"checked_sub", 1, false, false},
    {"checked_mul", 1, false, false},
    {"checked_div", 1, false, false},
    {"checked_neg", 0, false, false},
    {"checked_pow", 1, false, true},
    {"wrapping_add", 1, false, false},
    {"wrapping_sub", 1, false, false},
    {"wrapping_mul", 1, false, false},
    {"wrapping_neg", 0, false, false},
    {"saturating_add", 1, false, false},
    {"saturating_sub", 1, false, false},
    {"abs", 0, true, false},
    {"min", 1, false, false},
    {"max", 1, false, false},
    {"clamp", 2, false, false},
    {"trailing_zeros", 0, false, false},
    {"leading_zeros", 0, false, false},
    {"count_ones", 0, false, false},
    {"rotl", 1, false, false},
    {"rotr", 1, false, false},
}};

/// @brief Return kind of a floating-point method.
enum class FloatReturn : std::uint8_t {
  Same, ///< Same float type as receiver (`f32` or `f64`).
  Bool, ///< `bool`.
  Bits, ///< `u32` for `f32`, `u64` for `f64`.
};

/// @brief One method of `f32` and `f64`.
struct FloatMethod {
  std::string_view name; ///< Name as written.
  std::size_t arity;     ///< Number of `Self` arguments besides the receiver.
  FloatReturn ret;       ///< Result type category.
};

constexpr std::array<FloatMethod, 33> kFloatMethods{{
    {"is_nan", 0, FloatReturn::Bool},
    {"is_infinite", 0, FloatReturn::Bool},
    {"is_finite", 0, FloatReturn::Bool},
    {"abs", 0, FloatReturn::Same},
    {"floor", 0, FloatReturn::Same},
    {"ceil", 0, FloatReturn::Same},
    {"round", 0, FloatReturn::Same},
    {"trunc", 0, FloatReturn::Same},
    {"sqrt", 0, FloatReturn::Same},
    {"min", 1, FloatReturn::Same},
    {"max", 1, FloatReturn::Same},
    {"clamp", 2, FloatReturn::Same},
    {"copysign", 1, FloatReturn::Same},
    {"mul_add", 2, FloatReturn::Same},
    {"to_bits", 0, FloatReturn::Bits},
    {"sin", 0, FloatReturn::Same},
    {"cos", 0, FloatReturn::Same},
    {"tan", 0, FloatReturn::Same},
    {"asin", 0, FloatReturn::Same},
    {"acos", 0, FloatReturn::Same},
    {"atan", 0, FloatReturn::Same},
    {"atan2", 1, FloatReturn::Same},
    {"sinh", 0, FloatReturn::Same},
    {"cosh", 0, FloatReturn::Same},
    {"tanh", 0, FloatReturn::Same},
    {"exp", 0, FloatReturn::Same},
    {"exp2", 0, FloatReturn::Same},
    {"ln", 0, FloatReturn::Same},
    {"log2", 0, FloatReturn::Same},
    {"log10", 0, FloatReturn::Same},
    {"log", 1, FloatReturn::Same},
    {"hypot", 1, FloatReturn::Same},
    {"cbrt", 0, FloatReturn::Same},
}};

} // namespace

void IntegerMethods::offer_names(support::Closest& near) {
  for (const IntegerMethod& method : kMethods)
    near.offer(method.name);
  near.offer("checked_as");
}

void IntegerMethods::offer_float_names(support::Closest& near) {
  for (const FloatMethod& method : kFloatMethods)
    near.offer(method.name);
}

TypeId IntegerMethods::option_of(TypeId value, source::SourceSpan span) {
  const std::string name = "std.core.Option";
  const auto decl = sema_.enum_decls_.find(name);
  if (decl == sema_.enum_decls_.end()) {
    sema_.report_once(Code::S0006, "this method needs 'Option' from std.core", span);
    return sema_.mod_.types.error_ty();
  }
  return Generics(sema_).instantiate_generic_enum(name, decl->second, std::vector<TypeId>{value},
                                                  span);
}

std::unique_ptr<HirExpr> IntegerMethods::lower(std::unique_ptr<HirExpr>& recv, TypeId recv_ty,
                                               const ast::FieldExpr& fld, const ast::CallExpr& call,
                                               source::SourceSpan span) {
  if (const auto* fl = std::get_if<FloatType>(&sema_.mod_.types.get(recv_ty).kind)) {
    const auto* const method = std::ranges::find(kFloatMethods, fld.field, &FloatMethod::name);
    if (method == kFloatMethods.end())
      return nullptr;
    if (!fld.generic_args.empty()) {
      sema_.diag_.report(
          Code::S0009,
          support::format("'{}' expects 0 type argument(s), got {}", fld.field,
                          fld.generic_args.size()),
          span);
      return sema_.error_expr(span);
    }
    if (call.args.size() != method->arity) {
      sema_.diag_.report(
          Code::S0016,
          support::format("'{}' expects {} argument(s), got {}", fld.field, method->arity,
                          call.args.size()),
          span);
      return sema_.error_expr(span);
    }
    HirCall hc;
    hc.callee_name = support::format("$tulia_f_{}", fld.field);
    if (recv->type != recv_ty) {
      const auto at = recv->span;
      recv = std::make_unique<HirExpr>(HirExpr{
          .type = recv_ty,
          .span = at,
          .kind = HirDeref{.target = std::move(recv)},
      });
    }
    hc.args.push_back(std::move(recv));
    for (const ast::Expr* arg : call.args) {
      auto operand = sema_.lower_expr(arg, recv_ty);
      if (operand->type != recv_ty) {
        if (operand->type != sema_.mod_.types.error_ty())
          sema_.diag_.report(Code::S0010,
                             support::format("the argument of '{}' must be '{}', not '{}'",
                                             fld.field, sema_.mod_.types.to_string(recv_ty),
                                             sema_.mod_.types.to_string(operand->type)),
                             operand->span, "convert it with 'as'");
        return sema_.error_expr(span);
      }
      hc.args.push_back(std::move(operand));
    }
    const TypeId result = method->ret == FloatReturn::Bool ? sema_.mod_.types.bool_ty()
                          : method->ret == FloatReturn::Bits
                              ? (fl->bits == 32 ? sema_.mod_.types.intern_unsigned(32)
                                                : sema_.mod_.types.u64_ty())
                              : recv_ty;
    return std::make_unique<HirExpr>(HirExpr{.type = result, .span = span, .kind = std::move(hc)});
  }

  if (!sema_.mod_.types.is_fixed_int(recv_ty))
    return nullptr;
  const bool is_conversion = fld.field == "checked_as";
  const auto* const method = std::ranges::find(kMethods, fld.field, &IntegerMethod::name);
  if (!is_conversion && method == kMethods.end())
    return nullptr;
  if (!is_conversion && method->signed_only &&
      !std::holds_alternative<SignedIntType>(sema_.mod_.types.get(recv_ty).kind))
    return nullptr;

  const std::size_t types = is_conversion ? 1 : 0;
  const std::size_t numbers = is_conversion ? 0 : method->arity;
  if (fld.generic_args.size() != types) {
    sema_.diag_.report(Code::S0009,
                       support::format("'{}' expects {} type argument(s), got {}", fld.field, types,
                                       fld.generic_args.size()),
                       span, is_conversion ? "write 'x.checked_as![u8]()'" : "");
    return sema_.error_expr(span);
  }
  if (call.args.size() != numbers) {
    sema_.diag_.report(Code::S0016,
                       support::format("'{}' expects {} argument(s), got {}", fld.field, numbers,
                                       call.args.size()),
                       span);
    return sema_.error_expr(span);
  }

  TypeId number = recv_ty;
  if (is_conversion) {
    number = sema_.resolve_type(fld.generic_args[0], *sema_.cur_type_env_, sema_.cur_owner_struct_);
    if (number == sema_.mod_.types.error_ty())
      return sema_.error_expr(span);
    if (!sema_.mod_.types.is_fixed_int(number) && number != sema_.mod_.types.char_ty()) {
      sema_.diag_.report(Code::S0034,
                         support::format("'checked_as' converts to a fixed-width "
                                         "integer or a 'char', not to '{}'",
                                         sema_.mod_.types.to_string(number)),
                         span);
      return sema_.error_expr(span);
    }
  }

  HirCall hc;
  hc.callee_name = support::format("$tulia_{}", fld.field);
  if (recv->type != recv_ty) {
    const auto at = recv->span;
    recv = std::make_unique<HirExpr>(HirExpr{
        .type = recv_ty,
        .span = at,
        .kind = HirDeref{.target = std::move(recv)},
    });
  }
  hc.args.push_back(std::move(recv));
  const TypeId expected_arg =
      !is_conversion && method->exp_u32 ? sema_.mod_.types.intern_unsigned(32) : recv_ty;
  for (const ast::Expr* arg : call.args) {
    auto operand = sema_.lower_expr(arg, expected_arg);
    if (operand->type != expected_arg) {
      if (operand->type != sema_.mod_.types.error_ty())
        sema_.diag_.report(Code::S0010,
                           support::format("the argument of '{}' must be '{}', not '{}'", fld.field,
                                           sema_.mod_.types.to_string(expected_arg),
                                           sema_.mod_.types.to_string(operand->type)),
                           operand->span, "convert it with 'as'");
      return sema_.error_expr(span);
    }
    hc.args.push_back(std::move(operand));
  }
  const TypeId result = fld.field.starts_with("checked_") ? option_of(number, span) : number;
  if (result == sema_.mod_.types.error_ty())
    return sema_.error_expr(span);
  return std::make_unique<HirExpr>(HirExpr{.type = result, .span = span, .kind = std::move(hc)});
}

} // namespace tulia::sema
