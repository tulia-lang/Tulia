/// @file
/// @brief Computes constant expressions, and checks that numbers fit their types.

#include "constant_operators.hpp"
#include "constant_types.hpp"
#include "constants.hpp"
#include "integer_ranges.hpp"
#include "lengths.hpp"
#include "module_analyzer.hpp"

#include "tulia/ast/expressions.hpp"
#include "tulia/ast/operators.hpp"
#include "tulia/diag/codes.hpp"
#include "tulia/diag/diagnostic.hpp"
#include "tulia/support/format.hpp"
#include "tulia/support/target_features.hpp"

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace tulia::sema {

using namespace tulia::hir;

std::optional<ConstValue> Constants::eval_const_expr(const ast::Expr* expr, TypeId expected) {
  auto folded = fold(expr, expected);
  return folded ? std::optional(std::move(folded->value)) : std::nullopt;
}

std::optional<Constants::Folded> Constants::settle(std::optional<ConstValue> value, TypeId own,
                                                   TypeId expected, source::SourceSpan span) {
  if (!value)
    return std::nullopt;
  const TypeId type = own != kInvalidTypeId ? own : expected;
  const auto* number = std::get_if<BigInt>(&*value);
  if (number == nullptr || type == kInvalidTypeId)
    return Folded{.value = std::move(*value), .type = own};
  if (!validate_int_fits_type(*number, type, span)) {
    a_.const_failed_ = true;
    return std::nullopt;
  }
  if (type == a_.mod_.types.f32_ty())
    value = ConstValue{static_cast<double>(number->to_float())};
  else if (type == a_.mod_.types.f64_ty())
    value = ConstValue{number->to_double()};
  return Folded{.value = std::move(*value), .type = own};
}

std::optional<Constants::Folded> Constants::fold(const ast::Expr* expr, TypeId expected) {
  if (expr == nullptr)
    return std::nullopt;
  const auto untyped = [&](ConstValue value) {
    return settle(std::move(value), kInvalidTypeId, expected, expr->span);
  };
  return std::visit(
      [&](const auto& e) -> std::optional<Folded> {
        using T = std::decay_t<decltype(e)>;
        if constexpr (std::is_same_v<T, ast::IntLitExpr>) {
          if (e.is_deferred) {
            if (expected != kInvalidTypeId &&
                !reject_deferred_int_if_oversized(e.raw, expected, expr->span))
              return std::nullopt;
            return untyped(ConstValue{e.parsed_value()});
          }
          return untyped(ConstValue{e.value});
        } else if constexpr (std::is_same_v<T, ast::FloatLitExpr>) {
          const bool is_f32 = expected == a_.mod_.types.f32_ty();
          const double value = is_f32 ? static_cast<double>(e.value_f32) : e.value;
          validate_float_fits_type(value, is_f32 ? expected : a_.mod_.types.f64_ty(), expr->span);
          return untyped(ConstValue{value});
        } else if constexpr (std::is_same_v<T, ast::BoolLitExpr>) {
          return untyped(ConstValue{e.value});
        } else if constexpr (std::is_same_v<T, ast::CharLitExpr>) {
          return untyped(ConstValue{e.codepoint});
        } else if constexpr (std::is_same_v<T, ast::StringLitExpr>) {
          return e.is_bytes ? std::nullopt : untyped(ConstValue{std::string(e.value)});
        } else if constexpr (std::is_same_v<T, ast::IdentExpr>) {
          const std::string name(e.name);
          if (const auto* loc = a_.lookup_local(name)) {
            // Also without a value: it hides a constant of that name.
            return settle(loc->is_const ? loc->const_val : std::nullopt,
                          a_.cur_fn_->locals[loc->id].type, expected, expr->span);
          }
          if (auto length = Lengths(a_).number(name))
            return Folded{.value = std::move(*length), .type = a_.mod_.types.usize_ty()};
          return named_constant(a_.resolve_local_or_qualified(name));
        } else if constexpr (std::is_same_v<T, ast::FieldExpr>) {
          // `module.NAME`; a local of that name hides the module.
          const auto* base = std::get_if<ast::IdentExpr>(&e.target->kind);
          if (base == nullptr || a_.lookup_local(base->name) != nullptr)
            return std::nullopt;
          const std::string* imported = a_.find_import(base->name, e.target->span);
          return imported == nullptr
                     ? std::nullopt
                     : named_constant(a_.imported_item(*imported, e.field, e.target->span));
        } else if constexpr (std::is_same_v<T, ast::CastExpr>) {
          if (e.is_fits)
            return std::nullopt;
          const auto inner = fold(e.operand, kInvalidTypeId);
          if (!inner)
            return std::nullopt;
          ConstantTypes types(a_);
          const TypeId to = types.target(e.target_type);
          return settle(types.cast(inner->value, to), to, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::UnaryExpr>) {
          return fold_operator(e, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::BinaryExpr>) {
          return fold_operator(e, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::CallExpr>) {
          if (e.args.empty()) {
            if (const auto* fld = std::get_if<ast::FieldExpr>(&e.callee->kind)) {
              if (const auto* base = std::get_if<ast::IdentExpr>(&fld->target->kind);
                  base != nullptr && base->generic_args.empty() &&
                  (base->name == "f32" || base->name == "f64") &&
                  (fld->field == "infinity" || fld->field == "nan")) {
                const TypeId fty =
                    base->name == "f32" ? a_.mod_.types.f32_ty() : a_.mod_.types.f64_ty();
                const double val = fld->field == "infinity"
                                       ? std::numeric_limits<double>::infinity()
                                       : std::numeric_limits<double>::quiet_NaN();
                return Folded{.value = ConstValue{val}, .type = fty};
              }
            }
          }
          auto value = target_question(e);
          return value ? untyped(std::move(*value)) : std::nullopt;
        } else {
          return std::nullopt;
        }
      },
      expr->kind);
}

std::optional<Constants::Folded> Constants::named_constant(const std::string& name) {
  auto value = const_value_of(name);
  if (!value)
    return std::nullopt;
  return Folded{.value = std::move(*value), .type = a_.resolved_consts_.at(name).first};
}

std::optional<Constants::Folded> Constants::fold_operator(const ast::UnaryExpr& e, TypeId expected,
                                                          source::SourceSpan span) {
  // `-128` is an `i8`, though 128 is not.
  const auto* literal = std::get_if<ast::IntLitExpr>(&e.operand->kind);
  if (literal != nullptr && literal->is_deferred && e.op == ast::UnaryOp::Neg &&
      expected != kInvalidTypeId) {
    const std::string neg_raw = "-" + diag::shorten_middle(literal->raw, 40);
    if (!reject_deferred_int_if_oversized(neg_raw, expected, span))
      return std::nullopt;
  }
  auto inner = literal != nullptr && e.op == ast::UnaryOp::Neg
                   ? std::optional(Folded{.value = literal->parsed_value(), .type = kInvalidTypeId})
                   : fold(e.operand, expected);
  if (!inner)
    return std::nullopt;
  const TypeId type = inner->type != kInvalidTypeId ? inner->type : expected;
  std::optional<std::uint32_t> unsigned_bits;
  if (type != kInvalidTypeId) {
    if (const auto* u = std::get_if<UnsignedIntType>(&a_.mod_.types.get(type).kind))
      unsigned_bits = u->bits;
  }
  return settle(fold_unary(e.op, inner->value, unsigned_bits), inner->type, expected, span);
}

std::optional<Constants::Folded> Constants::fold_operator(const ast::BinaryExpr& e, TypeId expected,
                                                          source::SourceSpan span) {
  const TypeTable& types = a_.mod_.types;
  // What the result must be says nothing about two sides that are compared.
  const TypeId wanted = is_comparison(e.op) ? kInvalidTypeId : expected;
  auto lhs = fold(e.lhs, wanted);
  if (!lhs)
    return std::nullopt;
  // How far to shift is a number of its own: `1 << -1` is wrong for another reason than `-1`.
  const bool is_shift = e.op == ast::BinaryOp::Shl || e.op == ast::BinaryOp::Shr;
  auto rhs = fold(e.rhs, is_shift                      ? kInvalidTypeId
                         : lhs->type != kInvalidTypeId ? lhs->type
                                                       : wanted);
  if (!rhs)
    return std::nullopt;
  // A number without a type takes that of the other side.
  if (lhs->type == kInvalidTypeId && rhs->type != kInvalidTypeId)
    lhs = fold(e.lhs, rhs->type);
  if (!lhs)
    return std::nullopt;
  const TypeId own = lhs->type != kInvalidTypeId ? lhs->type : rhs->type;
  const TypeId type = own != kInvalidTypeId ? own : wanted;

  // `1 / 2.5`, where nothing but the other side says that it is a float.
  const auto to_real = [](ConstValue& value) {
    if (const auto* number = std::get_if<BigInt>(&value))
      value = ConstValue{number->to_double()};
  };
  if (std::holds_alternative<double>(lhs->value) || std::holds_alternative<double>(rhs->value)) {
    to_real(lhs->value);
    to_real(rhs->value);
  }
  // Those types divide without a remainder, which is left to the program.
  if (e.op == ast::BinaryOp::Div && (type == types.bigrat_ty() || type == types.bigfloat_ty()))
    return std::nullopt;

  auto value = fold_binary(e.op, lhs->value, rhs->value, type == types.f32_ty());
  if (is_comparison(e.op))
    return settle(std::move(value), types.bool_ty(), expected, span);
  // `<<` drops bits by definition, once the type is known.
  if (value && e.op == ast::BinaryOp::Shl && own != kInvalidTypeId) {
    const auto& kind = types.get(own).kind;
    const auto& number = std::get<BigInt>(*value);
    if (const auto* s = std::get_if<SignedIntType>(&kind))
      value = ConstValue{keep_low_bits(number, s->bits, true)};
    else if (const auto* u = std::get_if<UnsignedIntType>(&kind))
      value = ConstValue{keep_low_bits(number, u->bits, false)};
  }
  return settle(std::move(value), own, expected, span);
}

std::optional<ConstValue> Constants::target_question(const ast::CallExpr& e) {
  const auto* id = std::get_if<ast::IdentExpr>(&e.callee->kind);
  if (id == nullptr || e.args.size() != 1 || !id->generic_args.empty())
    return std::nullopt;
  // Only `std.target` asks for a value.
  const bool asks_feature = id->name == "target_has";
  if (!asks_feature && id->name != "__target_value")
    return std::nullopt;
  const auto arg = eval_const_expr(e.args[0], a_.mod_.types.str_ty());
  const auto* name = arg ? std::get_if<std::string>(&*arg) : nullptr;
  if (name == nullptr)
    return std::nullopt;
  if (asks_feature)
    return support::is_known_target_feature(*name)
               ? std::optional(ConstValue{a_.cur_target_features_.contains(*name)})
               : std::nullopt;
  const auto value = support::target_value(a_.target_info_, *name);
  return value ? std::optional(ConstValue{BigInt(static_cast<std::int64_t>(*value))})
               : std::nullopt;
}

TypeId Constants::default_int_type_for_literal(const BigInt& val) const {
  if (fits_signed_bits(val, 64))
    return a_.mod_.types.i64_ty();
  // Auto-promote unannotated integer literals exceeding i64 to bigint.
  return a_.mod_.types.bigint_ty();
}

bool Constants::reject_deferred_int_if_oversized(std::string_view raw, TypeId target,
                                                 source::SourceSpan span) {
  const auto& tk = a_.mod_.types.get(target).kind;
  if (std::holds_alternative<SignedIntType>(tk)) {
    a_.report_once(Code::S0004,
                   support::format("integer literal {} overflows signed type '{}'",
                                   diag::shorten_middle(raw, 40), a_.mod_.types.to_string(target)),
                   span);
    return false;
  }
  if (std::holds_alternative<UnsignedIntType>(tk)) {
    a_.report_once(Code::S0004,
                   support::format("integer literal {} does not fit unsigned type '{}'",
                                   diag::shorten_middle(raw, 40), a_.mod_.types.to_string(target)),
                   span);
    return false;
  }
  if (a_.mod_.types.is_float(target)) {
    std::string_view body = raw.starts_with('-') ? raw.substr(1) : raw;
    if (body.size() >= 2 && body[0] == '0' &&
        (body[1] == 'x' || body[1] == 'X' || body[1] == 'b' || body[1] == 'B' || body[1] == 'o' ||
         body[1] == 'O' || body[1] == 'z' || body[1] == 'Z')) {
      body.remove_prefix(2);
    }
    std::size_t pos = 0;
    while (pos < body.size() && (body[pos] == '0' || body[pos] == '_'))
      ++pos;
    std::size_t sig = 0;
    for (; pos < body.size(); ++pos) {
      if (body[pos] != '_' && ++sig > 1025) {
        a_.report_once(
            Code::S0004,
            support::format("this number is too large for '{}'", a_.mod_.types.to_string(target)),
            span);
        return false;
      }
    }
  }
  return true;
}

bool Constants::validate_int_fits_type(const BigInt& val, TypeId target, source::SourceSpan span) {
  const auto format_val = [&val]() -> std::string {
    const std::size_t bits = val.bit_length();
    if (bits > 1024)
      return support::format("<{}-bit integer>", bits);
    return diag::shorten_middle(val.to_string(), 40);
  };
  const auto& tk = a_.mod_.types.get(target).kind;
  if (const auto* s = std::get_if<SignedIntType>(&tk);
      s != nullptr && !fits_signed_bits(val, s->bits)) {
    a_.report_once(Code::S0004,
                   support::format("integer literal {} overflows signed type '{}'", format_val(),
                                   a_.mod_.types.to_string(target)),
                   span);
    return false;
  }
  if (const auto* u = std::get_if<UnsignedIntType>(&tk);
      u != nullptr && !fits_unsigned_bits(val, u->bits)) {
    a_.report_once(Code::S0004,
                   support::format("integer literal {} does not fit unsigned type '{}'",
                                   format_val(), a_.mod_.types.to_string(target)),
                   span);
    return false;
  }
  if (a_.mod_.types.is_float(target))
    return validate_float_fits_type(
        target == a_.mod_.types.f32_ty() ? static_cast<double>(val.to_float()) : val.to_double(),
        target, span);
  return true;
}

bool Constants::validate_float_fits_type(double value, TypeId target, source::SourceSpan span) {
  if (!std::isinf(value))
    return true;
  a_.report_once(
      Code::S0004,
      support::format("this number is too large for '{}'", a_.mod_.types.to_string(target)), span);
  return false;
}

} // namespace tulia::sema
