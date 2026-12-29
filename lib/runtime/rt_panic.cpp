/// @file
/// @brief Runtime trap and panic handling for `tulia_rt`.

#include "tulia/runtime/rt_panic.h"

#include "fault_inject.hpp"
#include "rt_trace.hpp"

#include "tulia/runtime/rt_string.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace {
std::atomic<TuliaTrapCallback> g_trap_handler{nullptr};
std::atomic<void (*)(std::FILE*)> g_panic_context_printer{nullptr};
} // namespace

namespace tulia::rt {

void set_panic_context_printer(void (*fn)(std::FILE*)) noexcept {
  g_panic_context_printer.store(fn, std::memory_order_release);
}

} // namespace tulia::rt

// Documented in rt_panic.h.
/// @cond
extern "C" {

void tulia_rt_set_trap_handler(TuliaTrapCallback cb) {
  g_trap_handler.store(cb, std::memory_order_release);
}

void tulia_rt_panic(const char* code, const char* message) {
  [[maybe_unused]] const tulia::rt::fault::ScopedSuppress suppress_faults;
  if (auto cb = g_trap_handler.load(std::memory_order_acquire)) {
    cb(code, message);
    return;
  }
  // What was printed comes before the message; the program stops anyhow.
  (void)tulia_rt_stdout_flush();
  std::fprintf(stderr, "panic[%s]: %s\n", code, message);
  if (auto printer = g_panic_context_printer.load(std::memory_order_acquire))
    printer(stderr);
  std::fflush(stderr);
  tulia::rt::print_trace(stderr);
  std::abort();
}

void tulia_rt_trap_stale_ref(uint64_t expected_gen, uint64_t actual_gen) {
  char msg[160];
  std::snprintf(msg, sizeof msg,
                "stale generational region pointer dereference (expected gen %llu, got %llu)",
                static_cast<unsigned long long>(expected_gen),
                static_cast<unsigned long long>(actual_gen));
  tulia_rt_panic("RT0002", msg);
}

} // extern "C"
/// @endcond

#if defined(TULIA_SANITIZED_RUNTIME)
// The sanitizers call these; their documentation describes them.
/// @cond
extern "C" {

// Settings of programs built with --asan or --race; ASAN_OPTIONS and TSAN_OPTIONS win over them.
// Running out of memory must reach the runtime, which stops with RT0003. They are in this file
// because the linker only takes files from the archive that something else needs.
const char* __asan_default_options();

const char* __asan_default_options() {
  return "allocator_may_return_null=1";
}

const char* __tsan_default_options();

const char* __tsan_default_options() {
  return "allocator_may_return_null=1";
}

} // extern "C"
/// @endcond
#endif
