/// @file
/// @brief How many threads the process has, also those that the runtime did not start.
#ifndef TULIA_RUNTIME_CORO_PROCESS_THREADS_HPP
#define TULIA_RUNTIME_CORO_PROCESS_THREADS_HPP

#include <cstddef>

namespace tulia::rt {

/// @brief Asks the system. Slow; only for a program that is about to be stopped.
/// @return The number of threads without those of a sanitizer, or 0 when it is not known.
[[nodiscard]] std::size_t count_process_threads();

} // namespace tulia::rt

#endif // TULIA_RUNTIME_CORO_PROCESS_THREADS_HPP
