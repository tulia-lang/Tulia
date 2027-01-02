/// @file
/// @brief Values of type `Any` and of unions.

#include "cleanup.hpp"
#include "formatting.hpp"
#include "ir_emitter_impl.hpp"
#include "relocation.hpp"

#include "tulia/ast/import_path.hpp"
#include "tulia/hir/drop_info.hpp"
#include "tulia/hir/expressions.hpp"
#include "tulia/support/format.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Instructions.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace tulia::codegen {

using namespace tulia::hir;

std::uint64_t IrEmitter::fnv1a64(std::string_view s) noexcept {
  std::uint64_t h = 14695981039346656037ULL;
  for (unsigned char c : s) {
    h ^= static_cast<std::uint64_t>(c);
    h *= 1099511628211ULL;
  }
  return h;
}

std::uint64_t IrEmitter::type_tag(TypeId ty) const {
  const std::string name = hir_.types.to_string(ty);
  if (opts_.type_versions.empty())
    return fnv1a64(name);
  std::string versioned = name;
  for (const ast::FullName& part : ast::full_names_in(name)) {
    const auto found =
        opts_.type_versions.find(part.module.empty() ? part.declaration : part.module);
    if (found != opts_.type_versions.end())
      versioned += support::format("#{}", found->second);
  }
  return fnv1a64(versioned);
}

llvm::Value* IrEmitter::get_type_desc(TypeId ty) {
  const std::string tname = hir_.types.to_string(ty);
  if (auto it = type_desc_cache_.find(tname); it != type_desc_cache_.end())
    return it->second;
  const std::uint64_t tid = type_tag(ty);
  const auto [size, align] = size_and_align(lower_type(ty));

  auto* desc_ty =
      llvm::StructType::get(ctx_, {i64_ty_, ptr_ty_, i64_ty_, i64_ty_, i64_ty_, ptr_ty_});
  llvm::Value* name_ptr = make_global_cstr(tname);
  auto* init = llvm::ConstantStruct::get(
      desc_ty, {llvm::ConstantInt::get(i64_ty_, tid), llvm::cast<llvm::Constant>(name_ptr),
                llvm::ConstantInt::get(i64_ty_, size), llvm::ConstantInt::get(i64_ty_, align),
                llvm::ConstantInt::get(i64_ty_, is_boxed_in_any(ty) ? 1 : 0),
                Formatting(*this).any_formatter(ty)});
  auto* gv = new llvm::GlobalVariable(mod_, desc_ty, true, llvm::GlobalValue::InternalLinkage, init,
                                      support::format("__tulia_td_{:016x}", tid));
  type_desc_cache_[tname] = gv;
  return gv;
}

bool IrEmitter::is_boxed_in_any(TypeId id) {
  llvm::Type* ty = lower_type(id);
  return type_needs_drop(hir_, id) ||
         (!ty->isVoidTy() &&
          mod_.getDataLayout().getTypeAllocSize(ty) > mod_.getDataLayout().getPointerSize());
}

llvm::Value* IrEmitter::emit_box_any(const HirBoxAny& box) {
  llvm::Value* val = emit_expr(box.value.get());
  llvm::Value* desc = get_type_desc(box.source_type);
  llvm::Value* data_ptr = nullptr;
  if (is_boxed_in_any(box.source_type)) {
    llvm::Constant* destroy = CleanupEmitter(*this).drop_descriptor(box.source_type);
    data_ptr = emit_shared_new(val->getType(), destroy);
    builder_.CreateStore(val, data_ptr);
    // Relocate region-owned payloads onto the heap so the boxed `Any` outlives any active region.
    if (type_needs_relocate(hir_, box.source_type) && active_region_slot_ != nullptr) {
      llvm::Value* reg = builder_.CreateLoad(ptr_ty_, active_region_slot_, "any.reg");
      auto* reloc_bb = llvm::BasicBlock::Create(ctx_, "any.reloc", cur_llvm_fn_);
      auto* done_bb = llvm::BasicBlock::Create(ctx_, "any.reloc.done", cur_llvm_fn_);
      builder_.CreateCondBr(builder_.CreateIsNotNull(reg), reloc_bb, done_bb);
      builder_.SetInsertPoint(reloc_bb);
      builder_.CreateCall(Relocation(*this).relocate_glue(box.source_type),
                          {data_ptr, reg, llvm::ConstantPointerNull::get(ptr_ty_)});
      builder_.CreateBr(done_bb);
      builder_.SetInsertPoint(done_bb);
    }
  } else {
    llvm::AllocaInst* tmp = create_entry_alloca(size_ty_, "any.inline");
    builder_.CreateStore(llvm::ConstantInt::get(size_ty_, 0), tmp);
    builder_.CreateStore(val, tmp);
    data_ptr = builder_.CreateIntToPtr(builder_.CreateLoad(size_ty_, tmp), ptr_ty_);
  }
  llvm::Value* agg = llvm::UndefValue::get(any_ty_);
  agg = builder_.CreateInsertValue(agg, desc, 0);
  agg = builder_.CreateInsertValue(agg, data_ptr, 1);
  return agg;
}

llvm::Value* IrEmitter::emit_union_wrap(const HirUnionWrap& uw, TypeId union_ty) {
  llvm::Value* payload = emit_expr(uw.value.get());
  llvm::Type* u_ll = lower_type(union_ty);
  llvm::AllocaInst* slot = create_entry_alloca(u_ll, "union.wrap");
  llvm::Value* tag_ptr = builder_.CreateStructGEP(u_ll, slot, 0);
  builder_.CreateStore(llvm::ConstantInt::get(i32_ty_, uw.member_index), tag_ptr);
  llvm::Value* pay_ptr = builder_.CreateStructGEP(u_ll, slot, 1);
  builder_.CreateStore(payload, pay_ptr);
  return builder_.CreateLoad(u_ll, slot);
}

} // namespace tulia::codegen
