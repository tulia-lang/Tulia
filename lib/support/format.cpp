/// @file
/// @brief Implementation of the shared formatting function.

#include "tulia/support/format.hpp"

namespace tulia::support {

std::string vformat(std::string_view text, std::format_args args) {
  return std::vformat(text, args);
}

} // namespace tulia::support
