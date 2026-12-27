/// @file
/// @brief The functions on integers that the compiler knows, such as `checked_add`.

#include "channel_emitter.hpp"
#include "char_range.hpp"
#include "comparison.hpp"
#include "ir_emitter_impl.hpp"
#include "packed.hpp"
#include "task_emitter.hpp"

#include "tulia/ast/operators.hpp"
#include "tulia/diag/codes.hpp"
#include "tulia/hir/expressions.hpp"
#include "tulia/support/format.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/Support/MathExtras.h>

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace tulia::codegen {

using namespace tulia::hir;

llvm::Value* IrEmitter::emit_option(TypeId option, llvm::Value* value, llvm::Value* is_none) {
  const auto& type = std::get<EnumType>(hir_.types.get(option).kind);
  const auto& variants = hir_.enums[type.enum_id].variants;
  const std::uint32_t some = variants[0].name == "Some" ? 0 : 1;
  llvm::Type* ety = enum_types_[type.enum_id];
  llvm::AllocaInst* slot = spill(llvm::Constant::getNullValue(ety), "option");
  builder_.CreateStore(builder_.CreateSelect(is_none, llvm::ConstantInt::get(i32_ty_, 1 - some),
                                             llvm::ConstantInt::get(i32_ty_, some)),
                       builder_.CreateStructGEP(ety, slot, 0));
  store_enum_payload(slot, type.enum_id, some, 0, value);
  return builder_.CreateLoad(ety, slot);
}

/// @brief Rotates an integer whose width is no power of two. LLVM's own instruction takes the count
///        without its sign, which is wrong for these, and fails for them above 128 bits.
/// @param builder Where the code goes.
/// @param value The integer.
/// @param count How far, in the same type; below zero it goes the other way.
/// @param to_left Whether to rotate towards the highest bit.
/// @param is_unsigned Whether the count has no sign.
/// @return The rotated integer.
static llvm::Value* emit_odd_rotation(llvm::IRBuilder<>& builder, llvm::Value* value,
                                      llvm::Value* count, bool to_left, bool is_unsigned) {
  llvm::Type* type = value->getType();
  const auto number = [type](std::uint64_t n) {
    return llvm::ConstantInt::get(type, n);
  };
  const unsigned width = type->getIntegerBitWidth();
  llvm::Value* rest = nullptr;
  if (is_unsigned) {
    rest = builder.CreateURem(count, number(width));
  } else {
    rest = builder.CreateSRem(count, number(width));
    llvm::Value* other_way = builder.CreateAdd(rest, number(width));
    rest = builder.CreateSelect(builder.CreateIsNeg(rest), other_way, rest);
  }
  // Two shifts for the second part: a single one by the whole width has no result.
  llvm::Value* others = builder.CreateSub(number(width - 1), rest);
  llvm::Value* first = to_left ? builder.CreateShl(value, rest) : builder.CreateLShr(value, rest);
  llvm::Value* second = to_left ? builder.CreateLShr(builder.CreateLShr(value, others), 1)
                                : builder.CreateShl(builder.CreateShl(value, others), 1);
  return builder.CreateOr(first, second);
}

std::optional<llvm::Value*> IrEmitter::emit_integer_builtin(const HirCall& call, TypeId res_ty) {
  std::string_view name = call.callee_name;
  if (!name.starts_with("$tulia_"))
    return std::nullopt;
  name.remove_prefix(std::string_view("$tulia_").size());
  if (name == "f_from_bits" && call.args.size() == 1) {
    llvm::Value* bits = emit_operands(call.args)[0];
    return builder_.CreateBitCast(bits, lower_type(res_ty));
  }
  if (name.starts_with("f_")) {
    const std::string_view fop = name.substr(2);
    const auto ops = emit_operands(call.args);
    llvm::Value* a = ops[0];
    llvm::Type* fty = a->getType();
    const bool is_f32 = fty->isFloatTy();
    if (fop == "is_nan")
      return builder_.CreateFCmpUNO(a, a);
    if (fop == "is_infinite") {
      llvm::Value* mag = builder_.CreateUnaryIntrinsic(llvm::Intrinsic::fabs, a);
      return builder_.CreateFCmpOEQ(mag, llvm::ConstantFP::getInfinity(fty));
    }
    if (fop == "is_finite") {
      llvm::Value* mag = builder_.CreateUnaryIntrinsic(llvm::Intrinsic::fabs, a);
      return builder_.CreateFCmpOLT(mag, llvm::ConstantFP::getInfinity(fty));
    }
    if (fop == "to_bits")
      return builder_.CreateBitCast(a, is_f32 ? i32_ty_ : i64_ty_);
    if (fop == "abs")
      return builder_.CreateUnaryIntrinsic(llvm::Intrinsic::fabs, a);
    if (fop == "floor")
      return builder_.CreateUnaryIntrinsic(llvm::Intrinsic::floor, a);
    if (fop == "ceil")
      return builder_.CreateUnaryIntrinsic(llvm::Intrinsic::ceil, a);
    if (fop == "round")
      return builder_.CreateUnaryIntrinsic(llvm::Intrinsic::round, a);
    if (fop == "trunc")
      return builder_.CreateUnaryIntrinsic(llvm::Intrinsic::trunc, a);
    if (fop == "sqrt")
      return builder_.CreateUnaryIntrinsic(llvm::Intrinsic::sqrt, a);
    if (fop == "min")
      return builder_.CreateBinaryIntrinsic(llvm::Intrinsic::minnum, a, ops[1]);
    if (fop == "max")
      return builder_.CreateBinaryIntrinsic(llvm::Intrinsic::maxnum, a, ops[1]);
    if (fop == "clamp") {
      llvm::Value* lo = ops[1];
      llvm::Value* hi = ops[2];
      llvm::Value* bad = builder_.CreateFCmpUGT(lo, hi);
      emit_trap_if(bad, diag::Code::RT0015, "clamp bounds are invalid");
      llvm::Value* is_nan = builder_.CreateFCmpUNO(a, a);
      llvm::Value* hi_clamped = builder_.CreateSelect(builder_.CreateFCmpOGT(a, hi), hi, a);
      llvm::Value* clamped =
          builder_.CreateSelect(builder_.CreateFCmpOLT(hi_clamped, lo), lo, hi_clamped);
      return builder_.CreateSelect(is_nan, a, clamped);
    }
    if (fop == "copysign")
      return builder_.CreateBinaryIntrinsic(llvm::Intrinsic::copysign, a, ops[1]);
    if (fop == "mul_add")
      return builder_.CreateIntrinsic(llvm::Intrinsic::fma, {fty}, {a, ops[1], ops[2]});
    const auto call_libm1 = [&](std::string_view base) -> llvm::Value* {
      const std::string sym = is_f32 ? support::format("{}f", base) : std::string(base);
      auto fn = mod_.getOrInsertFunction(sym, llvm::FunctionType::get(fty, {fty}, false));
      return builder_.CreateCall(fn, {a});
    };
    const auto call_libm2 = [&](std::string_view base, llvm::Value* b) -> llvm::Value* {
      const std::string sym = is_f32 ? support::format("{}f", base) : std::string(base);
      auto fn = mod_.getOrInsertFunction(sym, llvm::FunctionType::get(fty, {fty, fty}, false));
      return builder_.CreateCall(fn, {a, b});
    };
    if (fop == "ln")
      return call_libm1("log");
    if (fop == "log") {
      llvm::Value* num = call_libm1("log");
      const std::string sym = is_f32 ? "logf" : "log";
      auto fn = mod_.getOrInsertFunction(sym, llvm::FunctionType::get(fty, {fty}, false));
      llvm::Value* den = builder_.CreateCall(fn, {ops[1]});
      return builder_.CreateFDiv(num, den);
    }
    if (fop == "atan2" || fop == "hypot")
      return call_libm2(fop, ops[1]);
    if (fop == "sin" || fop == "cos" || fop == "tan" || fop == "asin" || fop == "acos" ||
        fop == "atan" || fop == "sinh" || fop == "cosh" || fop == "tanh" || fop == "exp" ||
        fop == "exp2" || fop == "log2" || fop == "log10" || fop == "cbrt")
      return call_libm1(fop);
    return std::nullopt;
  }
  if (name == "abs" && call.args.size() == 1) {
    llvm::Value* a = emit_operands(call.args)[0];
    if (opts_.overflow_checks)
      emit_trap_if(emit_is_least(a), diag::Code::RT0016, "integer overflow in abs");
    llvm::Value* neg = builder_.CreateNeg(a);
    return builder_.CreateSelect(builder_.CreateIsNeg(a), neg, a);
  }
  if ((name == "min" || name == "max") && call.args.size() == 2) {
    const auto ops = emit_operands(call.args);
    const bool is_unsigned = is_unsigned_type(call.args[0]->type);
    const auto id = name == "min" ? (is_unsigned ? llvm::Intrinsic::umin : llvm::Intrinsic::smin)
                                  : (is_unsigned ? llvm::Intrinsic::umax : llvm::Intrinsic::smax);
    return builder_.CreateBinaryIntrinsic(id, ops[0], ops[1]);
  }
  if (name == "clamp" && call.args.size() == 3) {
    const auto ops = emit_operands(call.args);
    const bool is_unsigned = is_unsigned_type(call.args[0]->type);
    llvm::Value* bad = is_unsigned ? builder_.CreateICmpUGT(ops[1], ops[2])
                                   : builder_.CreateICmpSGT(ops[1], ops[2]);
    emit_trap_if(bad, diag::Code::RT0015, "clamp bounds are invalid");
    const auto max_id = is_unsigned ? llvm::Intrinsic::umax : llvm::Intrinsic::smax;
    const auto min_id = is_unsigned ? llvm::Intrinsic::umin : llvm::Intrinsic::smin;
    llvm::Value* raised = builder_.CreateBinaryIntrinsic(max_id, ops[0], ops[1]);
    return builder_.CreateBinaryIntrinsic(min_id, raised, ops[2]);
  }
  if ((name == "saturating_add" || name == "saturating_sub") && call.args.size() == 2) {
    const auto ops = emit_operands(call.args);
    const bool is_unsigned = is_unsigned_type(call.args[0]->type);
    const auto id = name == "saturating_add"
                        ? (is_unsigned ? llvm::Intrinsic::uadd_sat : llvm::Intrinsic::sadd_sat)
                        : (is_unsigned ? llvm::Intrinsic::usub_sat : llvm::Intrinsic::ssub_sat);
    return builder_.CreateBinaryIntrinsic(id, ops[0], ops[1]);
  }
  if (name == "trailing_zeros" || name == "leading_zeros" || name == "count_ones") {
    // Of all bits, so a zero has as many trailing zeros as its width.
    llvm::Value* a = emit_operands(call.args)[0];
    const auto id = name == "trailing_zeros"  ? llvm::Intrinsic::cttz
                    : name == "leading_zeros" ? llvm::Intrinsic::ctlz
                                              : llvm::Intrinsic::ctpop;
    if (id == llvm::Intrinsic::ctpop)
      return builder_.CreateUnaryIntrinsic(id, a);
    return builder_.CreateBinaryIntrinsic(id, a, builder_.getFalse());
  }
  if ((name == "rotl" || name == "rotr") && call.args.size() == 2) {
    const auto ops = emit_operands(call.args);
    if (!llvm::isPowerOf2_32(ops[0]->getType()->getIntegerBitWidth()))
      return emit_odd_rotation(builder_, ops[0], ops[1], name == "rotl",
                               is_unsigned_type(call.args[1]->type));
    const auto id = name == "rotl" ? llvm::Intrinsic::fshl : llvm::Intrinsic::fshr;
    return builder_.CreateIntrinsic(id, {ops[0]->getType()}, {ops[0], ops[0], ops[1]});
  }
  const bool wraps = name.starts_with("wrapping_");
  if (!wraps && !name.starts_with("checked_"))
    return std::nullopt;
  const std::string_view op = name.substr(name.find('_') + 1);

  const TypeId type = call.args[0]->type;
  const bool is_unsigned = is_unsigned_type(type);
  const auto operands = emit_operands(call.args);
  llvm::Value* a = operands[0];
  if (op == "as") {
    // Both ways in a type that holds every value of either.
    const auto& option = std::get<EnumType>(hir_.types.get(res_ty).kind);
    const TypeId to = hir_.enums[option.enum_id].type_args[0];
    llvm::Type* target = lower_type(to);
    if (to == hir_.types.char_ty())
      return emit_option(res_ty, builder_.CreateIntCast(a, target, !is_unsigned),
                         emit_is_no_char(builder_, a, is_unsigned));
    const bool to_unsigned = is_unsigned_type(to);
    llvm::Type* wide = builder_.getIntNTy(
        std::max(a->getType()->getIntegerBitWidth(), target->getIntegerBitWidth()) + 1);
    llvm::Value* value = builder_.CreateIntCast(a, target, !is_unsigned);
    llvm::Value* differs = builder_.CreateICmpNE(builder_.CreateIntCast(a, wide, !is_unsigned),
                                                 builder_.CreateIntCast(value, wide, !to_unsigned));
    return emit_option(res_ty, value, differs);
  }
  if (op == "pow") {
    llvm::Type* itype = a->getType();
    llvm::Value* exp = operands[1];
    const std::string helper_name = support::format(
        "__tulia_checked_pow_{}{}", is_unsigned ? 'u' : 'i', itype->getIntegerBitWidth());
    llvm::Function* power = mod_.getFunction(helper_name);
    if (power == nullptr) {
      llvm::Type* both = llvm::StructType::get(ctx_, {itype, i1_ty_});
      power = emit_helper_fn(helper_name, both, {itype, i32_ty_}, [&](llvm::Function* fn) {
        llvm::Value* one = llvm::ConstantInt::get(itype, 1);
        llvm::Value* exp_zero = llvm::ConstantInt::get(i32_ty_, 0);
        llvm::Value* exp_one = llvm::ConstantInt::get(i32_ty_, 1);
        auto* entry = builder_.GetInsertBlock();
        auto* loop = llvm::BasicBlock::Create(ctx_, "cpow.loop", fn);
        auto* body = llvm::BasicBlock::Create(ctx_, "cpow.body", fn);
        auto* done = llvm::BasicBlock::Create(ctx_, "cpow.done", fn);
        builder_.CreateBr(loop);
        builder_.SetInsertPoint(loop);
        auto* result = builder_.CreatePHI(itype, 2, "result");
        auto* square = builder_.CreatePHI(itype, 2, "square");
        auto* left = builder_.CreatePHI(i32_ty_, 2, "left");
        auto* lost = builder_.CreatePHI(i1_ty_, 2, "lost");
        builder_.CreateCondBr(builder_.CreateICmpEQ(left, exp_zero), done, body);
        builder_.SetInsertPoint(body);
        llvm::Value* odd = builder_.CreateTrunc(left, i1_ty_);
        const Overflowing product =
            emit_overflowing(ast::BinaryOp::Mul, is_unsigned, result, square);
        const Overflowing squared =
            emit_overflowing(ast::BinaryOp::Mul, is_unsigned, square, square);
        llvm::Value* rest = builder_.CreateLShr(left, exp_one);
        llvm::Value* lost_now = builder_.CreateOr(
            builder_.CreateAnd(odd, product.overflows),
            builder_.CreateAnd(builder_.CreateICmpNE(rest, exp_zero), squared.overflows));
        result->addIncoming(one, entry);
        result->addIncoming(builder_.CreateSelect(odd, product.value, result), body);
        square->addIncoming(fn->getArg(0), entry);
        square->addIncoming(squared.value, body);
        left->addIncoming(fn->getArg(1), entry);
        left->addIncoming(rest, body);
        lost->addIncoming(builder_.getFalse(), entry);
        lost->addIncoming(builder_.CreateOr(lost, lost_now), body);
        builder_.CreateBr(loop);
        builder_.SetInsertPoint(done);
        builder_.CreateAggregateRet(std::array<llvm::Value*, 2>{result, lost}.data(), 2);
      });
    }
    llvm::Value* both = builder_.CreateCall(power, {a, exp});
    return emit_option(res_ty, builder_.CreateExtractValue(both, 0),
                       builder_.CreateExtractValue(both, 1));
  }
  if (op == "div") {
    llvm::Value* b = operands[1];
    llvm::Value* bad = builder_.CreateIsNull(b);
    if (!is_unsigned)
      bad = builder_.CreateOr(
          bad, builder_.CreateAnd(
                   emit_is_least(a),
                   builder_.CreateICmpEQ(b, llvm::Constant::getAllOnesValue(b->getType()))));
    llvm::Value* safe = builder_.CreateSelect(bad, llvm::ConstantInt::get(b->getType(), 1), b);
    return emit_option(
        res_ty, is_unsigned ? builder_.CreateUDiv(a, safe) : builder_.CreateSDiv(a, safe), bad);
  }

  // `-a` is `0 - a`.
  llvm::Value* lhs = op == "neg" ? llvm::Constant::getNullValue(a->getType()) : a;
  llvm::Value* rhs = op == "neg" ? a : operands[1];
  const auto kind = op == "add"   ? ast::BinaryOp::Add
                    : op == "mul" ? ast::BinaryOp::Mul
                                  : ast::BinaryOp::Sub;
  if (wraps) {
    return kind == ast::BinaryOp::Add   ? builder_.CreateAdd(lhs, rhs)
           : kind == ast::BinaryOp::Mul ? builder_.CreateMul(lhs, rhs)
                                        : builder_.CreateSub(lhs, rhs);
  }
  const auto [value, overflows] = emit_overflowing(kind, is_unsigned, lhs, rhs);
  return emit_option(res_ty, value, overflows);
}

} // namespace tulia::codegen
