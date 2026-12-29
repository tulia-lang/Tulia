/// @file
/// @brief Tests for Phase 10 REPL trap recovery, definition replacement, and `@forget`.

#include "tulia/driver/repl.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/wait.h>

namespace fs = std::filesystem;

namespace {

/// @brief Evaluates @p line and asserts exit code 0, reporting captured streams on failure.
void eval_ok(tulia::driver::ReplSession& repl, std::string_view line, std::ostringstream& out,
             std::ostringstream& err) {
  const int rc = repl.eval_line(line, out, err);
  INFO("line: " << line);
  INFO("out: " << out.str());
  INFO("err: " << err.str());
  REQUIRE(rc == 0);
}

/// @brief Counts currently open file descriptors of this process on Linux.
/// @return Number of entries in `/proc/self/fd`.
std::size_t count_open_fds() {
  std::size_t count = 0;
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator("/proc/self/fd", ec)) {
    (void)entry;
    ++count;
  }
  return count;
}

} // namespace

TEST_CASE("REPL recovers cleanly from traps, destructors, mutexes, stack overflow, and segfaults",
          "[driver][repl][recovery]") {
  using tulia::driver::ReplSession;

  ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  eval_ok(repl, "import std.collections;", out, err);
  eval_ok(repl, "import std.sync;", out, err);
  eval_ok(repl, "const LIMIT = 10;", out, err);
  eval_ok(repl, "fun make_secret() -> i64 { println(\"SECRET_EFFECT\"); return 123; }", out, err);
  eval_ok(repl, "fun helper_boom() -> i64 { panic(\"from helper\"); }", out, err);

  // Runtime const prints once; after a trap it is cleared and NEVER re-executed.
  out.str("");
  eval_ok(repl, "const secret = make_secret();", out, err);
  CHECK(out.str() == "SECRET_EFFECT\n");

  // 1. Out-of-bounds index trap.
  eval_ok(repl, "var v = collections.Vec![i64](); v.push(1);", out, err);
  out.str("");
  err.str("");
  CHECK(repl.eval_line("v[10]", out, err) == 1);
  CHECK(err.str().contains("RT0010"));
  CHECK(err.str().contains("cleared variables:"));
  CHECK(err.str().contains("secret"));
  CHECK(err.str().contains("v"));
  CHECK_FALSE(out.str().contains("SECRET_EFFECT"));

  // Compile-time const LIMIT survived; runtime const `secret` is gone.
  out.str("");
  err.str("");
  eval_ok(repl, "LIMIT", out, err);
  CHECK(out.str() == "10 : i64\n");
  CHECK_FALSE(out.str().contains("SECRET_EFFECT"));
  CHECK(repl.eval_line("secret", out, err) == 1);
  CHECK(err.str().contains("S0006"));

  // 2. Division by zero.
  out.str("");
  err.str("");
  eval_ok(repl, "var zero = 0;", out, err);
  CHECK(repl.eval_line("1 / zero", out, err) == 1);
  CHECK(err.str().contains("RT0001"));

  // 3. Trap inside a helper function shows user frame and hides internal `$run` wrapper.
  out.str("");
  err.str("");
  CHECK(repl.eval_line("helper_boom()", out, err) == 1);
  CHECK(err.str().contains("RT0014"));
  CHECK(err.str().contains("helper_boom"));
  CHECK_FALSE(err.str().contains("$run"));

  // 4. Trap inside a destructor (on @forget).
  out.str("");
  err.str("");
  eval_ok(repl,
          "struct BadDrop { x: i64; fun drop(self: *mut Self) { if self.x == 1 { "
          "panic(\"bad drop\"); } } }",
          out, err);
  eval_ok(repl, "const bd = BadDrop.{ x: 1 };", out, err);
  CHECK(repl.eval_line("@forget bd", out, err) == 1);
  CHECK(err.str().contains("RT0014"));
  CHECK_FALSE(err.str().contains("__repl_drop_"));
  out.str("");
  err.str("");
  eval_ok(repl, "LIMIT + 1", out, err);
  CHECK(out.str() == "11 : i64\n");

  // 5. Trap while holding a Mutex.
  out.str("");
  err.str("");
  eval_ok(repl, "const m = sync.Mutex![i64](5);", out, err);
  CHECK(repl.eval_line("{ const g = m.lock(); panic(\"in lock\"); }", out, err) == 1);
  CHECK(err.str().contains("RT0014"));
  out.str("");
  err.str("");
  eval_ok(repl, "LIMIT + 2", out, err);
  CHECK(out.str() == "12 : i64\n");

  // 6. Stack overflow (`RT0017` or signal) recovers cleanly.
  out.str("");
  err.str("");
  eval_ok(repl, "fun recurse(n: i64) -> i64 { if n == 0 { return 0; } return recurse(n + 1) + 1; }",
          out, err);
  CHECK(repl.eval_line("recurse(1)", out, err) == 1);
  CHECK((err.str().contains("trapped") || err.str().contains("signal")));
  out.str("");
  err.str("");
  eval_ok(repl, "LIMIT + 3", out, err);
  CHECK(out.str() == "13 : i64\n");

  // 7. @[unsafe] null-pointer dereference (SIGSEGV) recovers cleanly.
  out.str("");
  err.str("");
  eval_ok(repl,
          "@[unsafe] fun crash_null() -> i64 { const p: *i64 = (0 as usize) as *i64; "
          "return p.*; }",
          out, err);
  CHECK(repl.eval_line("@[unsafe] { crash_null() }", out, err) == 1);
  // Some builds trap or raise SIGSEGV; either way the REPL survives and restarts.
  out.str("");
  err.str("");
  eval_ok(repl, "LIMIT + 4", out, err);
  CHECK(out.str() == "14 : i64\n");
}

TEST_CASE("REPL survives 100 consecutive traps with bounded FDs and zero zombies",
          "[driver][repl][recovery]") {
  using tulia::driver::ReplSession;

  ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  eval_ok(repl, "const BASE = 7;", out, err);
  eval_ok(repl, "1 + 1", out, err);
  const std::size_t fds_before = count_open_fds();

  for (int i = 0; i < 100; ++i) {
    out.str("");
    err.str("");
    REQUIRE(repl.eval_line("panic(\"loop\")", out, err) == 1);
  }

  out.str("");
  err.str("");
  eval_ok(repl, "BASE + 3", out, err);
  CHECK(out.str() == "10 : i64\n");

  const std::size_t fds_after = count_open_fds();
  CHECK(fds_after <= fds_before + 4);
  int status = 0;
  CHECK(::waitpid(-1, &status, WNOHANG) <= 0);
}

TEST_CASE("REPL replaces functions with ABI/summary checks, generics, and interface methods",
          "[driver][repl][recovery]") {
  using tulia::driver::ReplSession;

  ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  // 1. Same signature & identical summary, 3-level call chain.
  eval_ok(repl, "fun area(r: i64) -> i64 { return 3 * r * r; }", out, err);
  eval_ok(repl, "fun volume(r: i64, h: i64) -> i64 { return area(r) * h; }", out, err);
  eval_ok(repl, "fun total(r: i64, h: i64) -> i64 { return volume(r, h) + 1; }", out, err);
  out.str("");
  eval_ok(repl, "total(2, 5)", out, err);
  CHECK(out.str() == "61 : i64\n");

  out.str("");
  eval_ok(repl, "fun area(r: i64) -> i64 { return 4 * r * r; }", out, err);
  CHECK(out.str().contains("replaced area"));
  CHECK(out.str().contains("volume"));
  CHECK(out.str().contains("total"));
  out.str("");
  eval_ok(repl, "total(2, 5)", out, err);
  CHECK(out.str() == "81 : i64\n");

  // 2. Same signature, changed FunctionSummary: pure -> allocating String.
  eval_ok(repl, "fun tag(x: i64) -> i64 { return x + 1; }", out, err);
  eval_ok(repl, "fun use_tag(x: i64) -> i64 { return tag(x) * 2; }", out, err);
  out.str("");
  eval_ok(repl,
          "fun tag(x: i64) -> i64 { const s = String(\"alloc\"); return x + s.len() as i64; }", out,
          err);
  CHECK(out.str().contains("replaced tag"));
  out.str("");
  eval_ok(repl, "use_tag(3)", out, err);
  CHECK(out.str() == "16 : i64\n");

  // 3. Same signature, changed FunctionSummary: pure -> suspending (`time.sleep`).
  eval_ok(repl, "import std.time;", out, err);
  eval_ok(repl, "fun tick(x: i64) -> i64 { return x; }", out, err);
  eval_ok(repl, "fun call_tick(x: i64) -> i64 { return tick(x) + 1; }", out, err);
  out.str("");
  eval_ok(repl, "fun tick(x: i64) -> i64 { time.sleep(time.millis(0)); return x + 10; }", out, err);
  out.str("");
  eval_ok(repl, "call_tick(5)", out, err);
  CHECK(out.str() == "16 : i64\n");

  // 4. Pure -> waiting called from `op ==` is rejected (S0068) and invalidates the struct!
  eval_ok(repl, "fun cmp_helper(a: i64, b: i64) -> bool { return a == b; }", out, err);
  eval_ok(repl,
          "struct Key { v: i64; op ==(self: *Self, other: *Self) -> bool { "
          "return cmp_helper(self.v, other.v); } }",
          out, err);
  out.str("");
  eval_ok(repl,
          "fun cmp_helper(a: i64, b: i64) -> bool { time.sleep(time.millis(0)); return a == b; }",
          out, err);
  CHECK(out.str().contains("invalidated: Key"));
  CHECK(out.str().contains("S0068"));

  // 5. Changed signature invalidates dependents; replacing back restores them!
  out.str("");
  eval_ok(repl, "fun area(r: f64) -> f64 { return 3.0 * r * r; }", out, err);
  CHECK(out.str().contains("invalidated:"));
  CHECK(out.str().contains("volume"));
  err.str("");
  CHECK(repl.eval_line("volume(2, 5)", out, err) == 1);
  CHECK(err.str().contains("invalidated"));

  out.str("");
  err.str("");
  eval_ok(repl, "fun area(r: i64) -> i64 { return 5 * r * r; }", out, err);
  CHECK(out.str().contains("restored:"));
  CHECK(out.str().contains("volume"));
  out.str("");
  eval_ok(repl, "volume(2, 5)", out, err);
  CHECK(out.str() == "100 : i64\n");

  // 6. Generic function replacement.
  eval_ok(repl, "fun tweak![T: Numeric](x: T) -> T { return x + 1; }", out, err);
  out.str("");
  eval_ok(repl, "tweak(10)", out, err);
  CHECK(out.str() == "11 : i64\n");
  out.str("");
  eval_ok(repl, "fun tweak![T: Numeric](x: T) -> T { return x + 100; }", out, err);
  out.str("");
  eval_ok(repl, "tweak(10)", out, err);
  CHECK(out.str() == "110 : i64\n");

  // 7. Method in an interface vtable.
  eval_ok(repl, "interface Measurable { fun measure(self: *Self) -> i64; }", out, err);
  eval_ok(repl, "struct Box { w: i64; }", out, err);
  eval_ok(repl, "fun Box.measure(self: *Self) -> i64 { return self.w; }", out, err);
  eval_ok(repl, "fun read_m(m: *Measurable) -> i64 { return m.measure(); }", out, err);
  eval_ok(repl, "const b = Box.{ w: 7 };", out, err);
  out.str("");
  eval_ok(repl, "read_m(b.& as *Measurable)", out, err);
  CHECK(out.str() == "7 : i64\n");
  out.str("");
  eval_ok(repl, "fun Box.measure(self: *Self) -> i64 { return self.w * 10; }", out, err);
  out.str("");
  eval_ok(repl, "read_m(b.& as *Measurable)", out, err);
  CHECK(out.str() == "70 : i64\n");
}

TEST_CASE("REPL handles transitive type replacement and @forget with clean destructors",
          "[driver][repl][recovery]") {
  using tulia::driver::ReplSession;

  ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  eval_ok(repl, "import std.collections;", out, err);
  eval_ok(repl,
          "struct A { id: i64; fun drop(self: *mut Self) { println(f\"drop A {self.id}\"); } }",
          out, err);
  eval_ok(repl, "struct B { a: A; }", out, err);
  eval_ok(repl, "fun get_id(b: *B) -> i64 { return b.a.id; }", out, err);
  eval_ok(repl, "const a1 = A.{ id: 1 };", out, err);
  eval_ok(repl, "const b1 = B.{ a: A.{ id: 2 } };", out, err);
  eval_ok(repl, "var list = collections.Vec![A](); list.push(A.{ id: 3 });", out, err);

  // Replacing struct A runs destructors on a1, b1, and list in reverse creation order!
  out.str("");
  eval_ok(repl, "struct A { id: i64; extra: i64; }", out, err);
  const std::string rep_out = out.str();
  CHECK(rep_out.contains("drop A 3"));
  CHECK(rep_out.contains("drop A 2"));
  CHECK(rep_out.contains("drop A 1"));
  CHECK(rep_out.find("drop A 3") < rep_out.find("drop A 2"));
  CHECK(rep_out.find("drop A 2") < rep_out.find("drop A 1"));
  CHECK(rep_out.contains("cleared variables:"));
  CHECK(rep_out.contains("a1"));
  CHECK(rep_out.contains("b1"));
  CHECK(rep_out.contains("list"));

  // @forget on variables runs destructors immediately in reverse order.
  out.str("");
  eval_ok(repl,
          "struct Watch { n: i64; fun drop(self: *mut Self) { println(f\"watch {self.n}\"); } }",
          out, err);
  eval_ok(repl, "const w1 = Watch.{ n: 1 };", out, err);
  eval_ok(repl, "const w2 = Watch.{ n: 2 };", out, err);
  out.str("");
  eval_ok(repl, "@forget w1, w2;", out, err);
  CHECK(out.str().find("watch 2") < out.str().find("watch 1"));
  CHECK(repl.eval_line("w1", out, err) == 1);
  CHECK(err.str().contains("S0006"));

  // @forget unknown name returns error.
  err.str("");
  CHECK(repl.eval_line("@forget no_such_name", out, err) == 1);
  CHECK(err.str().contains("not defined"));

  // Chained `@forget fn; fun fn(...)` on one line, and rollback when replacement fails.
  out.str("");
  err.str("");
  eval_ok(repl, "fun sq(x: i64) -> i64 { return x * x; }", out, err);
  eval_ok(repl, "fun sq_plus(x: i64) -> i64 { return sq(x) + 1; }", out, err);
  CHECK(repl.eval_line("@forget sq; fun sq(x: i64) -> i64 { return \"bad\"; }", out, err) == 1);
  // Rollback preserved old `sq`!
  out.str("");
  err.str("");
  eval_ok(repl, "sq(4)", out, err);
  CHECK(out.str() == "16 : i64\n");

  // Valid chained `@forget sq; fun sq(...)` replaces `sq` and restores `sq_plus`!
  out.str("");
  err.str("");
  eval_ok(repl, "@forget sq; fun sq(x: i64) -> i64 { return x * x * x; }", out, err);
  out.str("");
  eval_ok(repl, "sq_plus(3)", out, err);
  CHECK(out.str() == "28 : i64\n");
}
