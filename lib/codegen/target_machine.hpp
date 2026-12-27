/// @file
/// @brief The LLVM TargetMachine for the host, shared by optimisation and object emission.

#ifndef TULIA_CODEGEN_TARGET_MACHINE_HPP
#define TULIA_CODEGEN_TARGET_MACHINE_HPP

#include "tulia/codegen/pass_pipeline.hpp"
#include "tulia/codegen/target_cpu.hpp"

#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>

#include <expected>
#include <memory>
#include <string>

namespace tulia::codegen {

/// @brief Registers the host target with LLVM, once per process.
void init_target_once();

/// @brief Makes a TargetMachine for the host at @p level.
/// @param level Optimisation level, which sets how hard code generation tries.
/// @param options Options such as where stack sizes are written.
/// @return The machine, or why LLVM could not make one.
/// @note The optimiser needs it too: without it LLVM knows no vector registers and no costs of the
///       target, and vectorizes nothing.
[[nodiscard]] std::expected<std::unique_ptr<llvm::TargetMachine>, std::string>
make_target_machine(OptLevel level, const llvm::TargetOptions& options = {});

} // namespace tulia::codegen

#endif // TULIA_CODEGEN_TARGET_MACHINE_HPP
