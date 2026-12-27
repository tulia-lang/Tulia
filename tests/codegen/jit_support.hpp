/// @file
/// @brief Helpers that compile a program and run its `main` in the JIT.

#ifndef TULIA_TESTS_CODEGEN_JIT_SUPPORT_HPP
#define TULIA_TESTS_CODEGEN_JIT_SUPPORT_HPP

#include "tulia/codegen/pass_pipeline.hpp"

#include <cstdint>
#include <expected>
#include <string>

/// @brief Runs a program whose `main` returns an `i64`.
/// @param src Complete source, without imports.
/// @param opt Optimization level.
/// @return Result of `main`, or the stage that failed.
std::expected<std::int64_t, std::string>
jit_run_i64(std::string src, tulia::codegen::OptLevel opt = tulia::codegen::OptLevel::O0);

/// @brief Runs a program whose `main` returns a `String`.
/// @param src Complete source, without imports.
/// @return Result of `main`, or the stage that failed.
std::expected<std::string, std::string> jit_run_str(std::string src);

#endif // TULIA_TESTS_CODEGEN_JIT_SUPPORT_HPP
