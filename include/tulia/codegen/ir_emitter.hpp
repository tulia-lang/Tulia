/// @file
/// @brief Typed HIR to LLVM 21 IR emitter supporting arbitrary iN, f-strings, bigint, Regions, Drop
///        elaboration, and dual-entry coroutines.

#ifndef TULIA_CODEGEN_IR_EMITTER_HPP
#define TULIA_CODEGEN_IR_EMITTER_HPP

#include "tulia/codegen/llvm_context.hpp"
#include "tulia/hir/fwd.hpp"
#include "tulia/source/source_buffer.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace tulia::support {
class Logger;
} // namespace tulia::support

namespace tulia::codegen {

/// @brief Symbol of `i64()`, which runs `main` and returns the exit status.
///
/// An `Err` returned by `main` is printed to stderr and gives status 1.
inline constexpr const char* kRunEntry = "__tulia_run";

/// @brief Layout and destructor metadata for one newly exported REPL session variable slot.
struct ReplSlotLayout {
  std::string external_symbol;       ///< Storage global symbol (e.g. `__repl_var_0`).
  std::string external_alive_symbol; ///< 1-byte alive flag symbol (e.g. `__repl_alive_0`).
  std::string dtor_symbol;           ///< Destructor symbol (`void(ptr)`), or empty if trivial.
  std::size_t size = 0;              ///< Storage size in bytes from LLVM DataLayout.
  std::size_t align = 1;             ///< Required alignment in bytes from LLVM DataLayout.
};

/// @brief Options controlling LLVM IR emission, debug metadata, and instrumentation.
struct EmitOptions {
  bool emit_entry_shim = false; ///< Wrap user `main` in C-ABI `int main(int argc, char** argv)`.
  bool emit_run_entry = false;  ///< Emit kRunEntry, which the JIT calls to run the program.
  std::string fuzz_entry = {};  ///< Emit `LLVMFuzzerTestOneInput` calling this `fun([]u8)`.
  /// When non-empty, emit a coroutine-backed `<repl_entry>$run` entry point and slot destructors.
  std::string repl_entry = {};
  /// Force coroutine (`$coro`) copies for all suspending functions even when `uses_coroutines()`
  /// is false (used when pre-compiling cached `std/*` units for the REPL session).
  bool force_coro = false;
  /// Optional output vector receiving layout/dtor metadata for `is_repl_export` slots.
  std::vector<ReplSlotLayout>* repl_slots_out = nullptr;
  std::vector<std::string> tests = {}; ///< Functions that kRunEntry can call: the program's first
                                       ///< argument is the index of one. Empty for `main`.
  bool emit_debug_info = false;        ///< Emit DWARF v5 debug info (`-g`) via `llvm::DIBuilder`.
  bool emit_line_tables = false; ///< Emit only DWARF line tables, for traces (`--trace=lines`).
  bool unwind_tables = true;     ///< Describe the stack frame of every function, which traces,
                                 ///< debuggers and profilers need to find its caller.
  bool frame_pointers = false;   ///< Preserve frame pointers (`"frame-pointer"="all"`).
  bool overflow_checks =
      false; ///< Stop the program when an operator's result does not fit its integer type.
  bool profile_alloc = false;        ///< Enable allocation counters (`--count=alloc`).
  bool profile_region = false;       ///< Enable region telemetry (`--count=region`).
  bool profile_coro = false;         ///< Enable coroutine telemetry (`--count=coro`).
  bool instrument_functions = false; ///< Emit function entry/exit trace hooks.
  /// Files of the program, the one with `SourceLocation::file` 0 first. Debug info and the messages
  /// of traps name them, and a failed `assert` quotes them. May be empty; they must live as long as
  /// the emission.
  std::vector<const source::SourceBuffer*> sources = {};
  /// When set, only the code of this module (`std/core`; empty for the program's own) is emitted,
  /// and the functions of other modules are only declared. Instances of generic functions and
  /// closures, which any module can need, are emitted where they are used, as `linkonce_odr`. A
  /// library module gets all its functions, so that its object serves every program.
  std::optional<std::string> unit = {};
  /// Versions of modules and of the program's own types, by name. A REPL session can hold an `Any`
  /// with a value of an old version of a type, which must not match the new one. Empty elsewhere.
  std::map<std::string, std::uint64_t, std::less<>> type_versions = {};
};

/// @brief Tells whether a program starts, waits for or stops coroutines.
///
/// Only then do functions get coroutine copies, so the object of a library module depends on it.
/// @param hir The whole program.
/// @return `true` when a function in it uses `cor`, `wait`, `yield;` or `select`.
[[nodiscard]] bool uses_coroutines(const hir::HirModule& hir);

/// @brief Lowers a verified Typed hir::HirModule into an `llvm::Module` bound to @p backend.
/// @param backend Owning LLVM 21 backend context.
/// @param hir_mod Typed HIR module produced by tulia::sema::SemanticAnalyzer.
/// @param opts Emission options controlling entry shim, DWARF, frame pointers, and telemetry.
/// @param logger Optional logger for codegen phase timings and diagnostics.
/// @return Verified owning `llvm::Module` on success, or an error string on lowering/verification
/// failure.
[[nodiscard]] std::expected<std::unique_ptr<llvm::Module>, std::string>
emit_llvm_ir(LlvmBackendContext& backend, const hir::HirModule& hir_mod, const EmitOptions& opts,
             support::Logger* logger = nullptr);

/// @brief Lowers a verified Typed hir::HirModule into an `llvm::Module` bound to @p backend.
/// @param backend Owning LLVM 21 backend context.
/// @param hir_mod Typed HIR module produced by tulia::sema::SemanticAnalyzer.
/// @param logger Optional logger for codegen phase timings and diagnostics.
/// @param emit_entry_shim When `true`, wraps user `main` in a C-ABI `int main(int argc, char**
/// argv)` startup shim.
/// @return Verified owning `llvm::Module` on success, or an error string on lowering/verification
/// failure.
[[nodiscard]] std::expected<std::unique_ptr<llvm::Module>, std::string>
emit_llvm_ir(LlvmBackendContext& backend, const hir::HirModule& hir_mod,
             support::Logger* logger = nullptr, bool emit_entry_shim = false);

} // namespace tulia::codegen

#endif // TULIA_CODEGEN_IR_EMITTER_HPP
