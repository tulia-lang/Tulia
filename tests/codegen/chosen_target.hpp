/// @file
/// @brief Choosing a target for a part of a test.

#ifndef TULIA_TESTS_CODEGEN_CHOSEN_TARGET_HPP
#define TULIA_TESTS_CODEGEN_CHOSEN_TARGET_HPP

#include "tulia/codegen/target_cpu.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace tulia::codegen {

/// @brief Makes code for a system while it exists, and for this machine again afterwards.
class ChosenTarget {
public:
  /// @brief Chooses it.
  /// @param triple `--target`.
  /// @param cpu `--target-cpu`, or empty for the default.
  explicit ChosenTarget(const std::string& triple, const std::string& cpu = "") {
    REQUIRE(select_target(triple).has_value());
    REQUIRE(select_target_cpu(cpu).has_value());
  }

  ~ChosenTarget() {
    (void)select_target("");
    (void)select_target_cpu("");
  }

  ChosenTarget(const ChosenTarget&) = delete;
  ChosenTarget& operator=(const ChosenTarget&) = delete;
};

} // namespace tulia::codegen

#endif // TULIA_TESTS_CODEGEN_CHOSEN_TARGET_HPP
