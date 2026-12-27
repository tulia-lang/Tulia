/// @file
/// @brief Parses command lines, for tests.
#ifndef TULIA_TESTS_DRIVER_PARSED_OPTIONS_HPP
#define TULIA_TESTS_DRIVER_PARSED_OPTIONS_HPP

#include "tulia/driver/driver.hpp"

#include <expected>
#include <string>
#include <vector>

namespace tulia::driver_tests {

using driver::DriverOptions;
using driver::parse_cli_args;

/// @brief Parses a command line.
/// @param args Arguments after the program name.
/// @return The options, or the error.
inline std::expected<DriverOptions, std::string> parse(std::vector<const char*> args) {
  args.insert(args.begin(), "tulia");
  return parse_cli_args(static_cast<int>(args.size()), args.data());
}

} // namespace tulia::driver_tests

#endif // TULIA_TESTS_DRIVER_PARSED_OPTIONS_HPP
