/// @file
/// @brief Implementation of LLVM 21 ORC `LLJIT` execution engine with bound `tulia_rt` symbols.

#include "tulia/codegen/jit_engine.hpp"

#include "runtime_functions.hpp"

#include "tulia/runtime/runtime_abi.h"
#include "tulia/support/format.hpp"
#include "tulia/support/logger.hpp"

#include <llvm/ExecutionEngine/Orc/Core.h>
#include <llvm/ExecutionEngine/Orc/Debugging/DebuggerSupport.h>
#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/ExecutionEngine/Orc/ThreadSafeModule.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/TargetSelect.h>

#include <mutex>
#include <ranges>
#include <utility>
#include <vector>

namespace tulia::codegen {

namespace {

/// @brief Ensures LLVM native JIT target registries are initialized once per process.
void init_native_jit_once() {
  static std::once_flag flag;
  std::call_once(flag, []() {
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    llvm::InitializeNativeTargetAsmParser();
  });
}

/// @brief Converts an `llvm::Error` into a human-readable string without exceptions.
/// @param err LLVM error to consume.
/// @return Formatted error text.
std::string consume_llvm_error(llvm::Error err) {
  std::string msg;
  llvm::handleAllErrors(std::move(err), [&](const llvm::ErrorInfoBase& info) {
    if (!msg.empty())
      msg += "; ";
    msg += info.message();
  });
  return msg;
}

/// @brief Registers every `tulia_rt_*` C ABI host symbol inside the ORC main JITDylib.
/// @param jit Target LLJIT instance.
/// @return Empty expected on success, or an LLVM error string.
std::expected<void, std::string> register_runtime_symbols(llvm::orc::LLJIT& jit) {
  llvm::orc::SymbolMap syms;
  for (const RuntimeFunction& function : runtime_functions()) {
    syms[jit.mangleAndIntern(function.name)] = {
        llvm::orc::ExecutorAddr::fromPtr(function.address),
        llvm::JITSymbolFlags::Exported,
    };
  }

  if (auto err = jit.getMainJITDylib().define(llvm::orc::absoluteSymbols(std::move(syms)))) {
    return std::unexpected(consume_llvm_error(std::move(err)));
  }
  return {};
}

} // namespace

/// @brief What the header keeps to itself, so that it needs no LLVM.
struct JitEngine::Impl {
  support::Logger* logger = nullptr;        ///< For the times of phases, or null.
  std::unique_ptr<llvm::orc::LLJIT> jit;    ///< LLVM's engine.
  std::vector<llvm::orc::JITDylib*> layers; ///< See begin_layer(); the newest is the last.

  /// @brief Lets a new library find what is in the layers, the newest first, and in the main one.
  /// @param library The library.
  void link_to_layers(llvm::orc::JITDylib& library) const {
    for (auto* const layer : std::views::reverse(layers))
      library.addToLinkOrder(*layer);
    library.addToLinkOrder(jit->getMainJITDylib());
  }
};

JitEngine::JitEngine(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

JitEngine::~JitEngine() {
  // Coroutines run code that is about to be unmapped. When some do not stop in time, it stays: the
  // process ends soon.
  if (tulia_rt_tasks_finish() == 0)
    (void)impl_.release();
}

std::expected<std::unique_ptr<JitEngine>, std::string> JitEngine::create(support::Logger* logger,
                                                                         bool traces) {
  init_native_jit_once();
  auto jit_or_err = llvm::orc::LLJITBuilder().create();
  if (!jit_or_err)
    return std::unexpected(consume_llvm_error(jit_or_err.takeError()));
  // Registered as for a debugger, the objects keep their symbols and line tables where the runtime
  // finds them when a trap prints its calls.
  if (traces) {
    if (auto err = llvm::orc::enableDebuggerSupport(**jit_or_err))
      return std::unexpected(consume_llvm_error(std::move(err)));
  }

  auto impl = std::make_unique<Impl>();
  impl->logger = logger;
  impl->jit = std::move(*jit_or_err);

  if (auto bound = register_runtime_symbols(*impl->jit); !bound)
    return std::unexpected(bound.error());

  return std::unique_ptr<JitEngine>(new JitEngine(std::move(impl)));
}

std::expected<void, std::string> JitEngine::add_module(std::unique_ptr<llvm::Module> module,
                                                       std::unique_ptr<llvm::LLVMContext> context) {
  support::ScopedPhaseTimer timer(impl_->logger, support::LogCategory::Codegen, "jit_add_module");
  module->setDataLayout(impl_->jit->getDataLayout());
  llvm::orc::ThreadSafeModule tsm(std::move(module), std::move(context));
  if (auto err = impl_->jit->addIRModule(std::move(tsm)))
    return std::unexpected(consume_llvm_error(std::move(err)));
  return {};
}

std::expected<void, std::string> JitEngine::add_object(const std::filesystem::path& object) {
  support::ScopedPhaseTimer timer(impl_->logger, support::LogCategory::Codegen, "jit_add_object");
  auto buffer = llvm::MemoryBuffer::getFile(object.string());
  if (!buffer)
    return std::unexpected(
        support::format("cannot read {}: {}", object.string(), buffer.getError().message()));
  if (auto err = impl_->jit->addObjectFile(std::move(*buffer)))
    return std::unexpected(consume_llvm_error(std::move(err)));
  return {};
}

std::expected<void, std::string> JitEngine::add_object_buffer(std::span<const std::byte> object,
                                                              std::string_view name,
                                                              std::string_view dylib_name) {
  support::ScopedPhaseTimer timer(impl_->logger, support::LogCategory::Codegen,
                                  "jit_add_object_buffer");
  const llvm::StringRef data(reinterpret_cast<const char*>(object.data()), object.size());
  auto buffer =
      llvm::MemoryBuffer::getMemBufferCopy(data, llvm::StringRef(name.data(), name.size()));
  llvm::orc::JITDylib* jd =
      impl_->layers.empty() ? &impl_->jit->getMainJITDylib() : impl_->layers.back();
  if (!dylib_name.empty()) {
    const llvm::StringRef jname(dylib_name.data(), dylib_name.size());
    jd = impl_->jit->getJITDylibByName(jname);
    if (jd == nullptr) {
      auto created = impl_->jit->createJITDylib(std::string(dylib_name));
      if (!created)
        return std::unexpected(consume_llvm_error(created.takeError()));
      jd = &*created;
      impl_->link_to_layers(*jd);
    }
  }
  if (auto err = impl_->jit->addObjectFile(*jd, std::move(buffer)))
    return std::unexpected(consume_llvm_error(std::move(err)));
  return {};
}

std::expected<void, std::string> JitEngine::begin_layer() {
  auto layer = impl_->jit->createJITDylib(support::format("layer {}", impl_->layers.size() + 1));
  if (!layer)
    return std::unexpected(consume_llvm_error(layer.takeError()));
  impl_->link_to_layers(*layer);
  impl_->layers.push_back(&*layer);
  return {};
}

std::expected<void, std::string> JitEngine::define_absolute_symbol(std::string_view symbol_name,
                                                                   void* address) {
  llvm::orc::SymbolMap syms;
  syms[impl_->jit->mangleAndIntern(llvm::StringRef(symbol_name.data(), symbol_name.size()))] = {
      llvm::orc::ExecutorAddr::fromPtr(address),
      llvm::JITSymbolFlags::Exported,
  };
  if (auto err =
          impl_->jit->getMainJITDylib().define(llvm::orc::absoluteSymbols(std::move(syms)))) {
    return std::unexpected(consume_llvm_error(std::move(err)));
  }
  return {};
}

std::expected<std::uintptr_t, std::string> JitEngine::lookup_address(std::string_view symbol_name,
                                                                     std::string_view dylib_name) {
  const llvm::StringRef sym_ref(symbol_name.data(), symbol_name.size());
  if (!dylib_name.empty()) {
    llvm::orc::JITDylib* jd =
        impl_->jit->getJITDylibByName(llvm::StringRef(dylib_name.data(), dylib_name.size()));
    if (jd == nullptr)
      return std::unexpected(support::format("unknown JITDylib '{}'", dylib_name));
    auto sym = impl_->jit->lookup(*jd, sym_ref);
    if (!sym)
      return std::unexpected(consume_llvm_error(sym.takeError()));
    return static_cast<std::uintptr_t>(sym->getValue());
  }
  auto sym = impl_->jit->lookup(sym_ref);
  if (!sym)
    return std::unexpected(consume_llvm_error(sym.takeError()));
  return static_cast<std::uintptr_t>(sym->getValue());
}

std::expected<std::int64_t, std::string> JitEngine::run_i64(std::string_view symbol_name,
                                                            std::string_view dylib_name) {
  auto addr = lookup_address(symbol_name, dylib_name);
  if (!addr)
    return std::unexpected(addr.error());
  using FnPtr = std::int64_t (*)();
  // NOLINTNEXTLINE(performance-no-int-to-ptr): LLVM gives addresses as numbers
  auto fn = reinterpret_cast<FnPtr>(*addr);
  const std::int64_t result = fn();
  tulia_rt_stdout_finish();
  return result;
}

std::expected<std::string, std::string> JitEngine::run_str(std::string_view symbol_name,
                                                           std::string_view dylib_name) {
  auto addr = lookup_address(symbol_name, dylib_name);
  if (!addr)
    return std::unexpected(addr.error());
  using FnPtr = void (*)(TuliaString*);
  // NOLINTNEXTLINE(performance-no-int-to-ptr): LLVM gives addresses as numbers
  auto fn = reinterpret_cast<FnPtr>(*addr);
  TuliaString text{};
  fn(&text);
  tulia_rt_stdout_finish();
  std::string out(text.length > 0 ? text.data : "", text.length);
  tulia_rt_mem_free(text.data);
  return out;
}

} // namespace tulia::codegen
