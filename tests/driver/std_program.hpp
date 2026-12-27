/// @file
/// @brief Helpers that run programs against the std of this source tree.

#ifndef TULIA_TESTS_DRIVER_STD_PROGRAM_HPP
#define TULIA_TESTS_DRIVER_STD_PROGRAM_HPP

#include "tulia/driver/driver.hpp"

#include <functional>
#include <string>

/// @brief Compiles a program against the in-tree std, runs it, and returns its exit code.
/// @param name Unique name of the temporary build directory.
/// @param src Complete source of `main.tul`.
/// @param command What the shell runs in the build directory.
/// @return Exit code, or -1 when building or running fails.
/// @note The program runs inside its build directory, which is removed afterwards.
/// @note ASan builds report leaks and memory errors through the exit code.
int run_std_program(const std::string& name, const std::string& src,
                    const std::string& command = "./program");

/// @brief Like run_std_program(), with options of the build changed first.
/// @param name Unique name of the temporary build directory.
/// @param src Complete source of `main.tul`.
/// @param adjust Changes the options of `tulia build`.
/// @param command What the shell runs in the build directory.
/// @return Exit code, or -1 when building or running fails.
int run_std_program_with(const std::string& name, const std::string& src,
                         const std::function<void(tulia::driver::DriverOptions&)>& adjust,
                         const std::string& command);

/// @brief Compiles a program that imports std and should be rejected.
/// @param name Unique temporary directory name.
/// @param src Contents of `main.tul`.
/// @return The diagnostics printed by the driver.
std::string std_errors(const std::string& name, const std::string& src);

#endif // TULIA_TESTS_DRIVER_STD_PROGRAM_HPP
