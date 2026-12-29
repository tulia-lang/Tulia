/// @file
/// @brief Scope-exit cleanup, drop glue, and ownership-flag emission.

#ifndef TULIA_LIB_CODEGEN_CLEANUP_HPP
#define TULIA_LIB_CODEGEN_CLEANUP_HPP

#include "emitter_state.hpp"

#include "tulia/hir/expressions.hpp"
#include "tulia/hir/module.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Value.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace tulia::codegen {

class IrEmitter;

/// @brief Scope-exit cleanup, drop glue, and ownership-flag emission.
class CleanupEmitter {
public:
  /// @brief Constructs the emitter part.
  /// @param emitter Owning IR emitter.
  explicit CleanupEmitter(IrEmitter& emitter) : e_(emitter) {}

  /// @brief Returns the address of the value bound to local @p id.
  /// @param id Input parameter.
  /// @return Emitted value or status.
  llvm::Value* local_ptr(LocalId id);

  /// @brief Binds local @p id to a value that stays owned by the place @p ptr.
  /// @param id Input parameter.
  /// @param ptr Input parameter.
  void alias_local(LocalId id, llvm::Value* ptr);

  /// @brief Creates an ownership flag that is clear on function entry.
  /// @return Emitted value or status.
  llvm::AllocaInst* create_flag();

  /// @brief `set_flag`.
  /// @param flag Input parameter.
  /// @param value Input parameter.
  void set_flag(llvm::AllocaInst* flag, bool value);

  /// @brief Registers the destruction of @p ptr with the current scope.
  /// @param type Input parameter.
  /// @param ptr Input parameter.
  /// @param flag Input parameter.
  /// @param is_temporary Input parameter.
  void push_drop(TypeId type, llvm::Value* ptr, llvm::AllocaInst* flag, bool is_temporary = false);

  /// @brief Takes ownership of the value just stored in local @p id, if the binding owns its value
  ///        at all.
  /// @param is_present Optional `i1` that tells whether there is a value.
  /// @param id Input parameter.
  void own_local(LocalId id, llvm::Value* is_present = nullptr);

  /// @brief Binds local @p id to the value at @p ptr, which keeps owning it.
  ///
  /// Numbers and shared handles are duplicated, other owning types aliased, and plain data copied.
  /// @param id Input parameter.
  /// @param ptr Input parameter.
  /// @param align Input parameter.
  void bind_borrowed(LocalId id, llvm::Value* ptr, llvm::Align align);

  /// @brief Calls a runtime function that retains or destroys a handle.
  /// @param fn Symbol from handle_clone_fn() or handle_drop_fn().
  /// @param val Handle; a function value or an `Any` is passed as its parts.
  /// @param type Type of @p val.
  void emit_handle_call(std::string_view fn, llvm::Value* val, TypeId type);

  /// @brief Duplicates a number or shared handle.
  /// @param val Input parameter.
  /// @param type Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_clone(llvm::Value* val, TypeId type);

  /// @brief Destroys the value of type @p type stored at @p ptr.
  /// @param region Active region handed to destructors that allocate.
  /// @param ptr Input parameter.
  /// @param type Input parameter.
  void emit_drop_at(llvm::Value* ptr, TypeId type, llvm::Value* region);

  /// @brief Returns `void(ptr value)` destroying a value kept in a region.
  /// @param type Input parameter.
  /// @return Emitted value or status.
  llvm::Function* region_dtor(TypeId type);

  /// @brief Returns a constant `TuliaDropDescriptor` (`{ plain, coro }`) for @p type, or null
  ///        pointer constant if @p type needs no destructor.
  /// @param type Concrete type whose destructor is erased behind `Any` or `Owned![I]`.
  /// @return Global pointer to `TuliaDropDescriptor`, or null pointer constant.
  llvm::Constant* drop_descriptor(TypeId type);

  /// @brief Emits or reuses a constant `TuliaDropDescriptor` global `{ plain, coro }`.
  /// @param name Unique descriptor symbol suffix.
  /// @param plain Synchronous `void(ptr)` destructor.
  /// @param coro Optional coroutine `ptr(ptr, ptr)` destructor, or nullptr.
  /// @return Global pointer to `TuliaDropDescriptor`.
  llvm::Constant* make_drop_descriptor(const std::string& name, llvm::Constant* plain,
                                       llvm::Constant* coro);

  /// @brief Emits a coroutine destructor helper `ptr(ptr result, ptr value)` running @p body in
  ///        coroutine mode (`in_coro_ == true`).
  /// @param name Unique LLVM function name.
  /// @param body Callback emitting the drop statements given the loaded `value` pointer.
  /// @return The emitted coroutine function.
  llvm::Function* emit_coro_drop_helper(const std::string& name,
                                        llvm::function_ref<void(llvm::Value*)> body);

  /// @brief Returns whether destroying @p type may suspend (including erased types).
  /// @param type Type to inspect.
  /// @return `true` when coroutine drop dispatch is needed.
  [[nodiscard]] bool type_drop_may_suspend(TypeId type) const;

  /// @brief Returns `void(ptr value, ptr region)` destroying an aggregate.
  ///
  /// A struct's own `drop` runs first, then its members in declaration order.
  /// @param type Input parameter.
  /// @return Emitted value or status.
  llvm::Function* drop_glue(TypeId type);

  /// @brief Emits the body of drop_glue() for @p type at @p ptr.
  /// @param type Input parameter.
  /// @param ptr Input parameter.
  /// @param region Input parameter.
  void emit_drop_members(TypeId type, llvm::Value* ptr, llvm::Value* region);

  /// @brief Destroys every element of the array at @p ptr, first to last.
  /// @param at Input parameter.
  /// @param ptr Input parameter.
  /// @param region Input parameter.
  void emit_drop_array(const ArrayType& at, llvm::Value* ptr, llvm::Value* region);

  /// @brief Emits the work of one cleanup entry at the current position.
  /// @param c Input parameter.
  void emit_cleanup(const Cleanup& c);

  /// @brief Emits all cleanups above @p depth for a jump, newest first.
  /// @note The stack is unchanged afterwards: other paths still owe the work.
  /// @param depth Input parameter.
  void emit_cleanups_for_jump(std::size_t depth);

  /// @brief Ends the scope that started at @p depth.
  /// @param depth Input parameter.
  void pop_cleanups(std::size_t depth);

  /// @brief Destroys the temporaries registered since @p depth, keeping variables declared
  ///        meanwhile.
  /// @param depth Input parameter.
  void end_statement(std::size_t depth);

  /// @brief Keeps a fresh value alive until its statement (or block) ends.
  /// @param val Owned value of type @p type.
  /// @param is_temporary `false` to keep it until the enclosing block ends.
  /// @return Slot holding the value, and its ownership flag.
  /// @param type Input parameter.
  std::pair<llvm::AllocaInst*, llvm::AllocaInst*> hold_temporary(llvm::Value* val, TypeId type,
                                                                 bool is_temporary = true);

private:
  IrEmitter& e_;
};

} // namespace tulia::codegen

#endif // TULIA_LIB_CODEGEN_CLEANUP_HPP
