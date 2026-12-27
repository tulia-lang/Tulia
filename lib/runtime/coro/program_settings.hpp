/// @file
/// @brief Reads from the environment how a program's coroutines are to run.
#ifndef TULIA_RUNTIME_CORO_PROGRAM_SETTINGS_HPP
#define TULIA_RUNTIME_CORO_PROGRAM_SETTINGS_HPP

#include "exit_wait.hpp"
#include "scheduler.hpp"

namespace tulia::rt {

/// @brief Reads `TULIA_WORKERS`, `TULIA_MAX_THREADS`, `TULIA_WORKER_STACK_KB`, `TULIA_NO_MONITOR`
///        and `TULIA_SCHED_SEED`.
/// @return Settings; by default a worker for each processor core that the system lets this process
///         use.
[[nodiscard]] SchedulerSettings read_program_settings();

/// @brief Reads `TULIA_EXIT_TIMEOUT_MS`, `TULIA_EXIT_REPORT_MS` and `TULIA_EXIT_DETAIL`.
/// @param otherwise What holds for those that are not set.
/// @return How the end of the program waits.
[[nodiscard]] ExitWait read_exit_wait(ExitWait otherwise);

} // namespace tulia::rt

#endif // TULIA_RUNTIME_CORO_PROGRAM_SETTINGS_HPP
