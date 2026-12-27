/// @file
/// @brief What the compiler tells LLVM about the functions of the runtime.

#ifndef TULIA_CODEGEN_RUNTIME_ATTRIBUTES_HPP
#define TULIA_CODEGEN_RUNTIME_ATTRIBUTES_HPP

namespace llvm {
class Function;
} // namespace llvm

namespace tulia::codegen {

/// @brief Marks a declaration of a `tulia_rt_*` function with what holds for it: none unwinds,
///        since the runtime is built without exceptions, and the functions that stop the program
///        never return and are rarely called, so LLVM moves their calls out of the hot path. Small
///        integers are widened as the C compiler of the target expects, see c_extension().
/// @param fn The declaration; others than `tulia_rt_*` are left alone.
void apply_runtime_attributes(llvm::Function& fn);

} // namespace tulia::codegen

#endif // TULIA_CODEGEN_RUNTIME_ATTRIBUTES_HPP
