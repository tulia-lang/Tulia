/// @file
/// @brief What a trap prints of the calls that led to it, at each level of `--trace`.

#include "std_program.hpp"

#include "tulia/driver/driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <optional>
#include <string>

using tulia::driver::DriverOptions;
using tulia::driver::TraceLevel;

namespace {

/// @brief A trap three calls below `main`.
constexpr const char* kDeep = R"SL(fun c(v: []i64, i: usize) -> i64 { return v[i]; }
fun b(v: []i64, i: usize) -> i64 { return c(v, i) + 1; }
fun a(v: []i64) -> i64 { return b(v, 9); }
fun main() {
    const arr = [1, 2, 3];
    println(a(arr[..]));
}
)SL";

/// @brief Runs the program and checks its standard error with a shell test.
/// @param name Unique name of the build directory.
/// @param src The program.
/// @param level `--trace`, or none for the default.
/// @param check Shell condition on the file `err`.
/// @return 0 when the condition holds.
int traced(const std::string& name, const char* src, std::optional<TraceLevel> level,
           const std::string& check) {
  return run_std_program_with(
      name, src, [level](DriverOptions& o) { o.trace = level; },
      "(./program 2> err; " + check + " || { cat err; exit 1; })");
}

/// @brief Makes a shell condition that the file `err` has these lines, one right after the other.
/// @param lines The lines. `grep -F` would take each of them as one more pattern, of which any may
///        match.
/// @return The condition.
std::string has_lines(const std::string& lines) {
  return "case \"$(cat err)\" in *'" + lines + "'*) ;; *) false ;; esac";
}

} // namespace

TEST_CASE("A trap shows each call with its line", "[driver][trace]") {
  // -O0 shows lines unless told otherwise.
  CHECK(traced("tulia_trace_lines", kDeep, std::nullopt,
               has_lines("  at c (main.tul:1)\n  at b (main.tul:2)\n  at a (main.tul:3)\n"
                         "  at main (main.tul:6)")) == 0);
}

TEST_CASE("A trap shows the function that ends with it", "[driver][trace]") {
  // The return address is then the first of the next function, so the call lies just before it.
  CHECK(traced("tulia_trace_last_call", R"SL(fun stop(n: i64) { if n > 2 { panic("too many"); } }
fun last(n: i64) { stop(n); }
fun next() { println("next"); }
fun main() { last(1); next(); last(7); }
)SL",
               std::nullopt,
               has_lines(
                   "  at stop (main.tul:1)\n  at last (main.tul:2)\n  at main (main.tul:4)")) == 0);
}

TEST_CASE("A trap shows only names with --trace=names", "[driver][trace]") {
  CHECK(traced("tulia_trace_names", kDeep, TraceLevel::Names,
               has_lines("  at c\n  at b\n  at a\n  at main")) == 0);
}

TEST_CASE("A trap shows every call of an optimised program", "[driver][trace]") {
  // None of these functions can unwind, which must not make LLVM leave out how to walk past them.
  CHECK(run_std_program_with(
            "tulia_trace_optimised", R"SL(@[noinline]
fun c(v: []i64, i: usize) -> i64 { return v[i]; }
@[noinline]
fun b(v: []i64, i: usize) -> i64 { return c(v, i) + 1; }
@[noinline]
fun a(v: []i64) -> i64 { return b(v, 9) * 3; }
fun main() {
    const arr = [1, 2, 3];
    println(a(arr[..]));
}
)SL",
            [](DriverOptions& o) { o.opt_level = tulia::codegen::OptLevel::O2; },
            "(./program 2> err; " + has_lines("  at c\n  at b\n  at a\n  at main") +
                " || { cat err; exit 1; })") == 0);
}

TEST_CASE("A trap shows no calls with --trace=none", "[driver][trace]") {
  CHECK(traced("tulia_trace_none", kDeep, TraceLevel::None,
               "grep -q 'panic\\[RT0010\\]' err && ! grep -q '  at c' err") == 0);
}

TEST_CASE("Only builds that can list calls describe every stack frame", "[driver][trace]") {
  const auto describes = [](const std::string& name,
                            const std::function<void(DriverOptions&)>& set) {
    return run_std_program_with(
               name, kDeep,
               [&](DriverOptions& o) {
                 o.emit = tulia::driver::Emit::Ir;
                 set(o);
               },
               "grep -q '^attributes .* uwtable' program") == 0;
  };
  CHECK(describes("tulia_trace_uw_default", [](DriverOptions&) {}));
  CHECK(!describes("tulia_trace_uw_none", [](DriverOptions& o) { o.trace = TraceLevel::None; }));
  // Debuggers, profilers and sanitizers list calls as well.
  CHECK(describes("tulia_trace_uw_debug", [](DriverOptions& o) {
    o.trace = TraceLevel::None;
    o.emit_debug_info = true;
  }));
  CHECK(describes("tulia_trace_uw_pointers", [](DriverOptions& o) {
    o.trace = TraceLevel::None;
    o.frame_pointers = true;
  }));
  CHECK(describes("tulia_trace_uw_asan", [](DriverOptions& o) {
    o.trace = TraceLevel::None;
    o.sanitizer = tulia::codegen::Sanitizer::Address;
  }));
}

TEST_CASE("A trap in a coroutine shows where it was started", "[driver][trace][timing]") {
  CHECK(traced("tulia_trace_coroutine", R"SL(fun work(n: i64) -> i64 {
    const v = [1, 2];
    return v[n as usize];
}
fun main() {
    const t = cor work(5);
    println(wait t);
}
)SL",
               std::nullopt,
               has_lines("  at work (main.tul:3)\n  in a coroutine started here:\n"
                         "  at main (main.tul:6)")) == 0);
}
