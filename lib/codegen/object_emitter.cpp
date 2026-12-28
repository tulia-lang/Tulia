/// @file
/// @brief Native `.o` object emission via LLVM 21 TargetMachine.

#include "tulia/codegen/object_emitter.hpp"

#include "target_machine.hpp"

#include "tulia/support/format.hpp"
#include "tulia/support/logger.hpp"

#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/Module.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/Triple.h>
#include <llvm/Transforms/Utils/ModuleUtils.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>

namespace tulia::codegen {

std::expected<void, std::string> emit_object_file(llvm::Module& module,
                                                  const std::filesystem::path& obj_path,
                                                  OptLevel opt_level, support::Logger* logger,
                                                  const std::filesystem::path& stack_usage) {
  support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen, "emit_object_file");
  llvm::TargetOptions opts;
  opts.StackUsageOutput = stack_usage.string();
  auto made = make_target_machine(opt_level, opts);
  if (!made)
    return std::unexpected(made.error());
  const std::unique_ptr<llvm::TargetMachine> tm = std::move(*made);
  module.setTargetTriple(tm->getTargetTriple());
  module.setDataLayout(tm->createDataLayout());

  std::error_code ec;
  llvm::raw_fd_ostream dest(obj_path.string(), ec, llvm::sys::fs::OF_None);
  if (ec) {
    return std::unexpected(
        support::format("failed to open object file '{}': {}", obj_path.string(), ec.message()));
  }

  llvm::legacy::PassManager pm;
  if (tm->addPassesToEmitFile(pm, dest, nullptr, llvm::CodeGenFileType::ObjectFile)) {
    return std::unexpected(std::string("TargetMachine cannot emit native object files"));
  }

  pm.run(module);
  dest.flush();
  return {};
}

std::expected<std::vector<std::byte>, std::string>
emit_object_buffer(llvm::Module& module, OptLevel opt_level, support::Logger* logger) {
  support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen, "emit_object_buffer");
  llvm::TargetOptions opts;
  auto made = make_target_machine(opt_level, opts);
  if (!made)
    return std::unexpected(made.error());
  const std::unique_ptr<llvm::TargetMachine> tm = std::move(*made);
  module.setTargetTriple(tm->getTargetTriple());
  module.setDataLayout(tm->createDataLayout());

  llvm::SmallVector<char, 0> raw;
  llvm::raw_svector_ostream dest(raw);
  llvm::legacy::PassManager pm;
  if (tm->addPassesToEmitFile(pm, dest, nullptr, llvm::CodeGenFileType::ObjectFile)) {
    return std::unexpected(std::string("TargetMachine cannot emit native object files"));
  }

  pm.run(module);
  std::vector<std::byte> out(raw.size());
  if (!raw.empty())
    std::memcpy(out.data(), raw.data(), raw.size());
  return out;
}

void require_fitting_runtime(llvm::Module& module, Sanitizer sanitizer) {
  const char* name = "tulia_rt_built_without_sanitizer";
  if (sanitizer == Sanitizer::Address)
    name = "tulia_rt_built_with_asan";
  else if (sanitizer == Sanitizer::Thread)
    name = "tulia_rt_built_with_race";
  llvm::Constant* const mark =
      module.getOrInsertGlobal(name, llvm::Type::getInt8Ty(module.getContext()));
  auto* const use =
      new llvm::GlobalVariable(module, mark->getType(), /*isConstant=*/true,
                               llvm::GlobalValue::PrivateLinkage, mark, "tulia.fitting_runtime");
  llvm::appendToUsed(module, {use}); // or the linker drops it with the question it asks
}

} // namespace tulia::codegen
