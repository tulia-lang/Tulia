/// @file
/// @brief Counts how often something came up, to see what is never tried.

#ifndef TULIA_TESTS_FUZZ_TALLY_HPP
#define TULIA_TESTS_FUZZ_TALLY_HPP

#include <cstddef>
#include <map>
#include <string_view>

namespace tulia::fuzz {

/// @brief How often each entry of a table was used.
using Tally = std::map<std::string_view, std::size_t>;

} // namespace tulia::fuzz

#endif // TULIA_TESTS_FUZZ_TALLY_HPP
