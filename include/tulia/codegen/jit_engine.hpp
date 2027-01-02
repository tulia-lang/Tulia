/// @file
/// @brief LLVM 21 ORC `LLJIT` in-process execution engine bound to `tulia_rt`.

#ifndef TULIA_CODEGEN_JIT_ENGINE_HPP
#define TULIA_CODEGEN_JIT_ENGINE_HPP

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>

// Documented where they are defined.
/// @cond
namespace tulia::support {
class Logger;
} // namespace tulia::support

namespace llvm {
class LLVMContext;
class Module;
} // namespace llvm

/// @endcond

namespace tulia::codegen {

/// @brief In-process LLVM 21 ORC `LLJIT` engine with all `tulia_rt_*` runtime symbols pre-bound.
class JitEngine {
public:
  /// @brief Creates and initializes a new ORC `LLJIT` instance bound to host `tulia_rt` symbols.
  /// @param logger Optional logger for JIT compilation and lookup traces.
  /// @param traces Registers the code as for a debugger, so that a trap can name its functions and
  ///        lines.
  /// @return Owning JitEngine on success, or an LLVM error string.
  [[nodiscard]] static std::expected<std::unique_ptr<JitEngine>, std::string>
  create(support::Logger* logger = nullptr, bool traces = false);

  /// @brief Destroys the underlying ORC `LLJIT` instance.
  ~JitEngine();

  JitEngine(const JitEngine&) = delete;
  JitEngine& operator=(const JitEngine&) = delete;

  /// @brief Transfers @p module and @p context into the JIT for compilation.
  /// @param module Verified LLVM module to compile.
  /// @param context Owning LLVMContext associated with @p module.
  /// @return Empty expected on success, or an LLVM error string.
  [[nodiscard]] std::expected<void, std::string>
  add_module(std::unique_ptr<llvm::Module> module, std::unique_ptr<llvm::LLVMContext> context);

  /// @brief Adds machine code that was compiled before, such as a module from the build cache.
  /// @param object Path of an object file made for this host.
  /// @return Empty expected on success, or why it could not be read or added.
  [[nodiscard]] std::expected<void, std::string> add_object(const std::filesystem::path& object);

  /// @brief Adds an in-memory relocatable native object buffer to the JIT.
  /// @param object Raw object bytes compiled for this host.
  /// @param name Logical buffer name for diagnostics and debug traces.
  /// @param dylib_name Optional child JITDylib name (created if absent, linking to all layers and
  ///        main); empty loads into the newest layer, or into the main JITDylib without one.
  /// @return Empty expected on success, or an LLVM error string.
  [[nodiscard]] std::expected<void, std::string>
  add_object_buffer(std::span<const std::byte> object, std::string_view name = "<repl>",
                    std::string_view dylib_name = {});

  /// @brief Starts a layer for code that takes the place of code loaded before.
  ///
  /// What is loaded from now on finds a symbol in the newest layer that has it. Code that is loaded
  /// already keeps using what it was linked with, so its closures and destructors stay valid.
  /// @return Empty expected on success, or an LLVM error string.
  [[nodiscard]] std::expected<void, std::string> begin_layer();

  /// @brief Defines a fixed host address as an exported symbol in the main JITDylib.
  /// @param symbol_name Unmangled symbol name.
  /// @param address Host memory address to bind.
  /// @return Empty expected on success, or an LLVM error string.
  [[nodiscard]] std::expected<void, std::string>
  define_absolute_symbol(std::string_view symbol_name, void* address);

  /// @brief Looks up a JIT-compiled symbol address by name.
  /// @param symbol_name Unmangled function symbol name.
  /// @param dylib_name Optional child JITDylib to search first; empty searches main.
  /// @return Raw function address on success, or a lookup error string.
  [[nodiscard]] std::expected<std::uintptr_t, std::string>
  lookup_address(std::string_view symbol_name, std::string_view dylib_name = {});

  /// @brief Invokes a nullary JIT-compiled function returning `int64_t`.
  /// @param symbol_name Target function name (e.g. `"main"`).
  /// @param dylib_name Optional child JITDylib to search first.
  /// @return Returned 64-bit integer, or an error string.
  [[nodiscard]] std::expected<std::int64_t, std::string> run_i64(std::string_view symbol_name,
                                                                 std::string_view dylib_name = {});

  /// @brief Calls a JIT-compiled `fun(out: *mut String)` with an empty `String`.
  /// @param symbol_name Target function name.
  /// @param dylib_name Optional child JITDylib to search first.
  /// @return Copy of the text it wrote, or an error string.
  [[nodiscard]] std::expected<std::string, std::string> run_str(std::string_view symbol_name,
                                                                std::string_view dylib_name = {});

private:
  struct Impl;
  explicit JitEngine(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

} // namespace tulia::codegen

#endif // TULIA_CODEGEN_JIT_ENGINE_HPP
