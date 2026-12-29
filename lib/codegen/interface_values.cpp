/// @file
/// @brief Interfaces as values: their tables of methods, and calls through them.
///
/// A pointer to an interface is `{ptr value, ptr table}`. A table is a constant, made once for each
/// type and interface, and is laid out as `TuliaObjectTable` in `rt_shared.h`, with the methods
/// after it in the order of the interface. Every method in it takes a region as its last argument,
/// whether it needs one or not.

#include "cleanup.hpp"
#include "coroutine_calls.hpp"
#include "ir_emitter_impl.hpp"
#include "relocation.hpp"

#include "tulia/hir/drop_info.hpp"
#include "tulia/hir/expressions.hpp"
#include "tulia/hir/interface_set.hpp"
#include "tulia/support/format.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Instructions.h>

#include <string>
#include <variant>
#include <vector>

namespace tulia::codegen {

using namespace tulia::hir;

namespace {

/// Words in a table before its first method.
constexpr unsigned kTableHead = 4;

/// @brief Formats the canonical runtime vtable suffix for an `InterfaceType` (ignoring `+ Send`).
/// @param types Type table used to format generic arguments.
/// @param iface Interface-value type.
/// @return Canonical interface set name without `+ Send`.
std::string runtime_iface_key(const TypeTable& types, const InterfaceType& iface) {
  auto format_entry = [&](const InterfaceEntry& e) {
    if (e.args.empty())
      return e.name;
    std::string out = e.name + "![";
    for (std::size_t i = 0; i < e.args.size(); ++i) {
      if (i > 0)
        out += ", ";
      out += types.to_string(e.args[i]);
    }
    out += ']';
    return out;
  };
  if (iface.entries.size() > 1) {
    std::string out;
    for (std::size_t i = 0; i < iface.entries.size(); ++i) {
      if (i > 0)
        out += " + ";
      out += format_entry(iface.entries[i]);
    }
    return out;
  }
  if (!iface.entries.empty())
    return format_entry(iface.entries[0]);
  return format_entry(
      InterfaceEntry{.iface_id = iface.iface_id, .name = iface.name, .args = iface.args});
}

} // namespace

llvm::Constant* IrEmitter::interface_table(TypeId type, TypeId iface) {
  const auto& wanted = std::get<InterfaceType>(hir_.types.get(iface).kind);
  const auto emit_for = [&](auto& self, const InterfaceType& current) -> llvm::Constant* {
    const std::string name = support::format("__tulia_table_{}_{}", hir_.types.to_string(type),
                                             runtime_iface_key(hir_.types, current));
    if (auto* made = mod_.getNamedGlobal(name))
      return made;
    const auto& kind = hir_.types.get(type).kind;
    const auto* st = std::get_if<StructType>(&kind);
    const std::string& owner = st != nullptr ? st->name : std::get<EnumType>(kind).name;

    llvm::Constant* none = llvm::ConstantPointerNull::get(ptr_ty_);
    llvm::Constant* destroy = none;
    if (type_needs_drop(hir_, type)) {
      destroy = emit_helper_fn(support::format("__tulia_object_drop_{}", name), void_ty_, {ptr_ty_},
                               [&](llvm::Function* fn) {
                                 CleanupEmitter(*this).emit_drop_at(fn->getArg(0), type, none);
                                 builder_.CreateRetVoid();
                               });
    }
    const auto number = [&](std::uint64_t value) {
      return llvm::ConstantExpr::getIntToPtr(llvm::ConstantInt::get(size_ty_, value), ptr_ty_);
    };
    const auto [size, align] = size_and_align(lower_type(type));
    std::vector<llvm::Constant*> entries{
        destroy, number(size), number(align),
        type_needs_relocate(hir_, type) ? Relocation(*this).relocate_glue(type) : none};
    const auto merged = merged_interface_methods(hir_, current);
    for (const MergedInterfaceMethod& mm : merged) {
      const auto& method = hir_.interfaces[mm.iface_id].methods[mm.method_index];
      const std::string callee = support::format("{}.{}", owner, method.name);
      auto found = fn_map_.find(callee);
      if (found == fn_map_.end() && method.name == "dup")
        found = fn_map_.find(callee + "$derived");
      if (found == fn_map_.end()) {
        report_internal_error(
            support::format("internal error: method '{}' was not lowered", callee));
        return none;
      }
      const auto* meta = fn_meta_.at(callee);
      llvm::Function* fn = found->second;
      if (!meta->allocates) {
        std::vector<llvm::Type*> params(fn->getFunctionType()->params());
        params.push_back(ptr_ty_);
        fn = emit_helper_fn(support::format("{}.{}", name, method.name), fn->getReturnType(),
                            params, [&](llvm::Function* with_region) {
                              std::vector<llvm::Value*> args;
                              for (llvm::Argument& arg : with_region->args())
                                args.push_back(&arg);
                              args.pop_back();
                              llvm::CallInst* result = builder_.CreateCall(found->second, args);
                              if (result->getType()->isVoidTy())
                                builder_.CreateRetVoid();
                              else
                                builder_.CreateRet(result);
                            });
      }
      llvm::Function* coro_fn = nullptr;
      if (has_coro_copy(*meta)) {
        llvm::Function* raw_coro = coro_fn_map_.at(callee);
        coro_fn = raw_coro;
        if (!meta->allocates) {
          std::vector<llvm::Type*> params(raw_coro->getFunctionType()->params());
          params.push_back(ptr_ty_);
          coro_fn = emit_helper_fn(support::format("{}.{}$coro", name, method.name), ptr_ty_,
                                   params, [&](llvm::Function* with_region) {
                                     std::vector<llvm::Value*> args;
                                     for (llvm::Argument& arg : with_region->args())
                                       args.push_back(&arg);
                                     args.pop_back();
                                     builder_.CreateRet(builder_.CreateCall(raw_coro, args));
                                   });
        }
      }
      entries.push_back(CoroutineCalls(*this).fn_descriptor(
          support::format("{}.{}", name, method.name), fn, coro_fn, meta->is_suspending));
    }
    // For multi-interface values, emit deterministic sub-table pointers for every proper non-empty
    // subset of `current.entries` immediately after the method slots (index `mask - 1`).
    if (current.entries.size() > 1 && current.entries.size() <= kMaxCombinedInterfaces) {
      const std::uint32_t limit = (1U << current.entries.size()) - 1U;
      for (std::uint32_t mask = 1; mask < limit; ++mask) {
        std::vector<InterfaceEntry> sub;
        for (std::size_t bit = 0; bit < current.entries.size(); ++bit) {
          if ((mask & (1U << bit)) != 0)
            sub.push_back(current.entries[bit]);
        }
        const auto primary = sub.front();
        const InterfaceType sub_iface{.iface_id = primary.iface_id,
                                      .name = primary.name,
                                      .args = primary.args,
                                      .entries = std::move(sub),
                                      .is_self = false,
                                      .is_send = false};
        entries.push_back(self(self, sub_iface));
      }
    }
    auto* layout = llvm::ArrayType::get(ptr_ty_, entries.size());
    return new llvm::GlobalVariable(mod_, layout, true, llvm::GlobalValue::InternalLinkage,
                                    llvm::ConstantArray::get(layout, entries), name);
  };
  return emit_for(emit_for, wanted);
}

llvm::Value* IrEmitter::emit_interface_value(const HirInterfaceValue& made, TypeId type) {
  llvm::Value* from = emit_expr(made.value.get());
  llvm::Value* table = interface_table(made.source_type, made.interface);
  llvm::Value* out = llvm::PoisonValue::get(lower_type(type));
  if (from->getType()->isPointerTy()) {
    out = builder_.CreateInsertValue(out, from, 0);
    return builder_.CreateInsertValue(out, table, 1);
  }
  // `Owned` is its address and arena; `OwnedObject` has the table between.
  out = builder_.CreateInsertValue(out, builder_.CreateExtractValue(from, 0), 0);
  out = builder_.CreateInsertValue(out, table, 1);
  return builder_.CreateInsertValue(out, builder_.CreateExtractValue(from, 1), 2);
}

llvm::Value* IrEmitter::emit_interface_call(const HirCall& call, std::vector<llvm::Value*> args,
                                            bool starts_task) {
  llvm::Value* object = args.front();
  args.front() = builder_.CreateExtractValue(object, 0);
  llvm::Value* desc_ptr = builder_.CreateLoad(
      ptr_ty_, builder_.CreateConstInBoundsGEP1_64(ptr_ty_, builder_.CreateExtractValue(object, 1),
                                                   kTableHead + call.interface_method));
  const auto& type = std::get<FunctionType>(hir_.types.get(call.type_arg).kind);
  return CoroutineCalls(*this).emit_descriptor_call(desc_ptr, args, type.ret, starts_task);
}

} // namespace tulia::codegen
