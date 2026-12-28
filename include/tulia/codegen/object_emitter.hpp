/// @file
/// @brief Native object (`.o`) emission via LLVM `TargetMachine` and AOT executable linking.

#ifndef TULIA_CODEGEN_OBJECT_EMITTER_HPP
#define TULIA_CODEGEN_OBJECT_EMITTER_HPP

#include "tulia/codegen/pass_pipeline.hpp"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

// Documented where they are defined.
/// @cond
namespace tulia::support {
class Logger;
} // namespace tulia::support

namespace llvm {
class Module;
} // namespace llvm

/// @endcond

namespace tulia::codegen {

/// @brief Emits a relocatable native object file (`.o`) for @p module using the host LLVM
/// TargetMachine.
/// @param module Verified LLVM module (its data layout and target triple are configured for host).
/// @param obj_path Destination `.o` path.
/// @param opt_level Optimization level applied to TargetMachine code generation.
/// @param logger Optional logger for phase timings.
/// @param stack_usage Where LLVM writes the size of each stack frame; empty for nowhere.
/// @return Empty expected on success, or an error description.
[[nodiscard]] std::expected<void, std::string>
emit_object_file(llvm::Module& module, const std::filesystem::path& obj_path,
                 OptLevel opt_level = OptLevel::O0, support::Logger* logger = nullptr,
                 const std::filesystem::path& stack_usage = {});

/// @brief Emits a relocatable native object file (`.o`) for @p module directly into memory.
/// @param module Verified LLVM module.
/// @param opt_level Optimization level applied to TargetMachine code generation.
/// @param logger Optional logger for phase timings.
/// @return Raw object file bytes on success, or an error description.
[[nodiscard]] std::expected<std::vector<std::byte>, std::string>
emit_object_buffer(llvm::Module& module, OptLevel opt_level = OptLevel::O0,
                   support::Logger* logger = nullptr);

/// @brief Makes an object link only with the runtime that fits the options it was made with.
///
/// For objects that something else than `tulia` links. ThreadSanitizer sees nothing of the plain
/// runtime, so a program made with `--race` would get reports about code that is right. The other
/// way round, races would go unnoticed. Instead the linker now says that `tulia_rt_built_with_race`
/// is missing, or another name of this kind.
/// @param module Module that is about to be emitted.
/// @param sanitizer Sanitizer that it was built with.
void require_fitting_runtime(llvm::Module& module, Sanitizer sanitizer);

} // namespace tulia::codegen

#endif // TULIA_CODEGEN_OBJECT_EMITTER_HPP
