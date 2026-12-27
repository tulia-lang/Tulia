/// @file
/// @brief Thin CLI entry point for the `tulia` compiler executable.

#include "tulia/driver/driver.hpp"
#include "tulia/runtime/rt_coro.h"
#include "tulia/runtime/rt_process.h"
#include "tulia/support/oom.hpp"

#include <iostream>

/// @brief Parses CLI arguments and delegates execution to tulia::driver::Driver.
/// @param argc Number of command-line arguments.
/// @param argv Array of command-line argument strings.
/// @return Exit status of the command, or `1` when the command line is wrong.
int main(int argc, char* argv[]) {
  tulia::support::install_compiler_oom_handler();
  const auto opts = tulia::driver::parse_cli_args(argc, argv);
  if (!opts) {
    std::cerr << "error: " << opts.error() << "\n'tulia help' lists the commands and options\n";
    return 1;
  }
  tulia::driver::Driver driver(*opts);
  const int status = driver.run(std::cin, std::cout, std::cerr, &std::clog);
  // `tulia run` runs the program in this process. Returning would destroy what its coroutines that
  // did not stop may still use.
  if (tulia_rt_tasks_finish() == 0) {
    std::cout.flush();
    tulia_rt_process_exit(status);
  }
  return status;
}
