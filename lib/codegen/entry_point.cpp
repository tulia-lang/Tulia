/// @file
/// @brief What the C entry calls: the program's `main`, or its tests, and the exit status.

#include "cleanup.hpp"
#include "coroutine_use.hpp"
#include "formatting.hpp"
#include "ir_emitter_impl.hpp"
#include "runtime_attributes.hpp"
#include "task_emitter.hpp"

#include "tulia/hir/drop_info.hpp"
#include "tulia/hir/module.hpp"

#include <llvm/IR/Attributes.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace tulia::codegen {

using namespace tulia::hir;

llvm::Function* IrEmitter::emit_run_entry() {
  llvm::Function* entry = nullptr;
  if (opts_.tests.empty()) {
    if (!fn_map_.contains("main"))
      return nullptr;
    entry = emit_status_function(kRunEntry, "main");
  } else {
    std::vector<llvm::Function*> tests;
    tests.reserve(opts_.tests.size());
    for (const std::string& test : opts_.tests)
      tests.push_back(emit_status_function("__tulia_test." + test, test));
    entry = emit_helper_fn(kRunEntry, i64_ty_, {}, [&](llvm::Function* fn) {
      llvm::Value* index = builder_.CreateCall(rt_fn("tulia_rt_test_index"), {});
      auto* none = llvm::BasicBlock::Create(ctx_, "none", fn);
      auto* choice = builder_.CreateSwitch(index, none, static_cast<unsigned>(tests.size()));
      for (std::size_t i = 0; i < tests.size(); ++i) {
        auto* block = llvm::BasicBlock::Create(ctx_, "test", fn);
        choice->addCase(llvm::ConstantInt::get(i64_ty_, i), block);
        builder_.SetInsertPoint(block);
        builder_.CreateRet(builder_.CreateCall(rt_fn("tulia_rt_test_status"),
                                               {builder_.CreateCall(tests[i], {})}));
      }
      builder_.SetInsertPoint(none);
      builder_.CreateRet(llvm::ConstantInt::get(i64_ty_, 2));
    });
  }
  entry->setLinkage(llvm::Function::ExternalLinkage);
  return entry;
}

llvm::Function* IrEmitter::emit_repl_entry_and_drops() {
  if (opts_.repl_entry.empty() || !fn_meta_.contains(opts_.repl_entry))
    return nullptr;
  const HirFunction& fn = *fn_meta_.at(opts_.repl_entry);
  llvm::Function* entry = nullptr;
  if (fn.ret_type == hir_.types.string_ty()) {
    llvm::Function* noop_status =
        emit_helper_fn(opts_.repl_entry + "$status", i64_ty_, {ptr_ty_},
                       [&](llvm::Function*) { builder_.CreateRet(builder_.getInt64(0)); });
    entry = emit_helper_fn(
        opts_.repl_entry + "$run_str", void_ty_, {ptr_ty_}, [&](llvm::Function* wrapper) {
          builder_.CreateCall(rt_fn("tulia_rt_stack_watch"), {});
          active_region_slot_ = create_entry_alloca(ptr_ty_, "__active_region");
          llvm::Value* no_region = llvm::ConstantPointerNull::get(ptr_ty_);
          builder_.CreateStore(no_region, active_region_slot_);
          std::vector<llvm::Value*> args{wrapper->getArg(0)};
          if (fn.allocates)
            args.push_back(no_region);
          llvm::CallInst* frame = builder_.CreateCall(coro_fn_map_.at(opts_.repl_entry), args);
          frame->setIsNoInline();
          builder_.CreateCall(rt_fn("tulia_rt_coro_run_main"),
                              {frame, noop_status, wrapper->getArg(0)});
          builder_.CreateRetVoid();
        });
  } else {
    entry = emit_status_function(opts_.repl_entry + "$run", opts_.repl_entry);
  }
  entry->setLinkage(llvm::Function::ExternalLinkage);

  for (const HirLocal& loc : fn.locals) {
    if (!loc.is_repl_export)
      continue;
    const auto [sz, al] = size_and_align(storage_type(loc.type));
    std::string dtor_sym;
    if (type_needs_drop(hir_, loc.type)) {
      dtor_sym = "__repl_drop_" + loc.external_symbol;
      llvm::Function* dtor =
          emit_helper_fn(dtor_sym, void_ty_, {ptr_ty_}, [&](llvm::Function* dfn) {
            CleanupEmitter(*this).emit_drop_at(dfn->getArg(0), loc.type,
                                               llvm::ConstantPointerNull::get(ptr_ty_));
            builder_.CreateRetVoid();
          });
      dtor->setLinkage(llvm::Function::ExternalLinkage);
    }
    if (opts_.repl_slots_out != nullptr) {
      opts_.repl_slots_out->push_back(ReplSlotLayout{
          .external_symbol = loc.external_symbol,
          .external_alive_symbol = loc.external_alive_symbol,
          .dtor_symbol = std::move(dtor_sym),
          .size = sz,
          .align = al > 0 ? al : 1,
      });
    }
  }
  return entry;
}

void IrEmitter::bind_repl_locals(const HirFunction& fn) {
  for (const HirLocal& loc : fn.locals) {
    if (!loc.is_repl_import && !loc.is_repl_export)
      continue;
    llvm::Constant* storage = mod_.getOrInsertGlobal(loc.external_symbol, local_types_[loc.id]);
    CleanupEmitter(*this).alias_local(loc.id, storage);
    if (!type_needs_drop(hir_, loc.type))
      continue;
    local_flags_[loc.id] = CleanupEmitter(*this).create_flag();
    if (loc.is_repl_import) {
      llvm::Constant* alive = mod_.getOrInsertGlobal(loc.external_alive_symbol, i8_ty_);
      llvm::Value* loaded = builder_.CreateLoad(i8_ty_, alive, "repl.alive");
      llvm::Value* is_live = builder_.CreateICmpNE(loaded, builder_.getInt8(0));
      builder_.CreateStore(is_live, local_flags_[loc.id]);
    }
  }
}

void IrEmitter::flush_repl_alive_flags() {
  if (cur_hir_fn_ == nullptr)
    return;
  for (const HirLocal& loc : cur_hir_fn_->locals) {
    if ((!loc.is_repl_import && !loc.is_repl_export) || local_flags_[loc.id] == nullptr)
      continue;
    llvm::Constant* alive = mod_.getOrInsertGlobal(loc.external_alive_symbol, i8_ty_);
    llvm::Value* flag = builder_.CreateLoad(i1_ty_, local_flags_[loc.id]);
    llvm::Value* byte = builder_.CreateZExt(flag, i8_ty_);
    builder_.CreateStore(byte, alive);
  }
}

llvm::Function* IrEmitter::emit_status_function(const std::string& symbol,
                                                const std::string& target) {
  const HirFunction& meta = *fn_meta_.at(target);
  const TypeId ret = meta.ret_type;
  llvm::Function* status_of = emit_result_status(symbol + ".status", ret);
  return emit_helper_fn(symbol, i64_ty_, {}, [&](llvm::Function*) {
    builder_.CreateCall(rt_fn("tulia_rt_stack_watch"), {});
    active_region_slot_ = create_entry_alloca(ptr_ty_, "__active_region");
    llvm::Value* no_region = llvm::ConstantPointerNull::get(ptr_ty_);
    builder_.CreateStore(no_region, active_region_slot_);
    std::vector<llvm::Value*> args;
    llvm::Type* rty = lower_type(ret);
    llvm::Value* place = no_region;
    if (!rty->isVoidTy())
      place = create_entry_alloca(rty, "main.ret");
    const bool run_as_coro = (!opts_.repl_entry.empty() && target == opts_.repl_entry) ||
                             (program_uses_coro_ && meta.is_suspending &&
                              (!meta.is_test || function_uses_coroutines(hir_, meta)));
    if (run_as_coro) {
      args.push_back(place);
      if (meta.allocates && target != "main")
        args.push_back(no_region);
      llvm::CallInst* frame = builder_.CreateCall(coro_fn_map_.at(target), args);
      frame->setIsNoInline();
      builder_.CreateRet(
          builder_.CreateCall(rt_fn("tulia_rt_coro_run_main"), {frame, status_of, place}));
    } else {
      if (meta.allocates && target != "main")
        args.push_back(no_region);
      llvm::CallInst* call_res = builder_.CreateCall(fn_map_.at(target), args);
      // Inlined, its frame would be made before the stack is watched, and the lines of the program
      // would be lost: there is no debug info here.
      call_res->setIsNoInline();
      if (!rty->isVoidTy())
        builder_.CreateStore(call_res, place);
      builder_.CreateRet(builder_.CreateCall(status_of, {place}));
    }
  });
}

llvm::Function* IrEmitter::emit_result_status(const std::string& symbol, TypeId type) {
  return emit_helper_fn(symbol, i64_ty_, {ptr_ty_}, [&](llvm::Function* fn) {
    active_region_slot_ = create_entry_alloca(ptr_ty_, "__active_region");
    builder_.CreateStore(llvm::ConstantPointerNull::get(ptr_ty_), active_region_slot_);
    llvm::Type* stored = lower_type(type);
    llvm::Value* result = stored->isVoidTy() ? nullptr : builder_.CreateLoad(stored, fn->getArg(0));
    if (const auto* choice = std::get_if<EnumType>(&hir_.types.get(type).kind)) {
      emit_error_status(result, type, choice->enum_id);
      return;
    }
    builder_.CreateRet(result != nullptr && stored->isIntegerTy()
                           ? builder_.CreateSExtOrTrunc(result, i64_ty_)
                           : llvm::ConstantInt::get(i64_ty_, 0));
  });
}

void IrEmitter::emit_error_status(llvm::Value* res, TypeId type, std::uint32_t enum_id) {
  llvm::Value* place = spill(res, "main.res");
  const auto& variants = hir_.enums[enum_id].variants;
  const auto err = std::ranges::find(variants, "Err", &HirEnumVariant::name);
  llvm::Value* is_err = err == variants.end()
                            ? static_cast<llvm::Value*>(builder_.getFalse())
                            : builder_.CreateICmpEQ(builder_.CreateExtractValue(res, 0),
                                                    llvm::ConstantInt::get(i32_ty_, err->tag));
  auto* err_bb = llvm::BasicBlock::Create(ctx_, "main.err", cur_llvm_fn_);
  auto* end_bb = llvm::BasicBlock::Create(ctx_, "main.end", cur_llvm_fn_);
  builder_.CreateCondBr(is_err, err_bb, end_bb);

  builder_.SetInsertPoint(err_bb);
  if (err != variants.end() && err->payload.size() == 1 &&
      !lower_type(err->payload[0])->isVoidTy()) {
    const std::size_t depth = cleanups_.size();
    llvm::Value* buf = Formatting(*this).begin_print();
    Formatting(*this).emit_append_cstr(buf, "error: ");
    llvm::Value* payload = builder_.CreateLoad(lower_type(err->payload[0]),
                                               enum_payload_ptr(place, enum_id, err->tag, 0));
    Formatting(*this).emit_value_to_fmt_buf(buf, payload, err->payload[0], Shown::Plain);
    Formatting(*this).end_print(buf, true, true);
    CleanupEmitter(*this).end_statement(depth);
  }
  builder_.CreateBr(end_bb);

  builder_.SetInsertPoint(end_bb);
  CleanupEmitter(*this).emit_drop_at(place, type, llvm::ConstantPointerNull::get(ptr_ty_));
  builder_.CreateRet(builder_.CreateZExt(is_err, i64_ty_));
}

} // namespace tulia::codegen
