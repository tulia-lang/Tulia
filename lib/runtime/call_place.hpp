/// @file
/// @brief A call of the program, as reports name it.
#ifndef TULIA_RUNTIME_CALL_PLACE_HPP
#define TULIA_RUNTIME_CALL_PLACE_HPP

#include <cstdint>

namespace tulia::rt {

/// @brief Where a function was when it called another one. What is unknown stays 0.
struct CallPlace {
  std::uintptr_t code = 0;        ///< address in the function
  const char* function = nullptr; ///< its name, for a program without symbols
  std::uint32_t line = 0;         ///< line of the call; 0: the line of `code`
};

} // namespace tulia::rt

#endif // TULIA_RUNTIME_CALL_PLACE_HPP
