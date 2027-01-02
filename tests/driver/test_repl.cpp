/// @file
/// @brief Comprehensive tests for the live out-of-process REPL session (Phase 09).

#include "tulia/driver/repl.hpp"
#include "tulia/support/file_read.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

/// @brief Creates a unique temporary directory removed on scope exit.
struct TempDir {
  fs::path path;

  explicit TempDir(std::string_view tag) {
    const auto base = fs::temp_directory_path();
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = base / ("tulia_repl_test_" + std::string(tag) + "_" + std::to_string(::getpid()) + "_" +
                   std::to_string(stamp));
    fs::create_directories(path);
  }

  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
  TempDir(TempDir&&) = delete;
  TempDir& operator=(TempDir&&) = delete;
};

/// @brief A project in a directory of its own, which is the current one while it lives.
class Project {
public:
  explicit Project(std::string_view tag) : dir_(tag), before_(fs::current_path()) {
    fs::current_path(dir_.path);
  }

  ~Project() {
    std::error_code ec;
    fs::current_path(before_, ec);
  }

  Project(const Project&) = delete;
  Project& operator=(const Project&) = delete;
  Project(Project&&) = delete;
  Project& operator=(Project&&) = delete;

  /// @brief Writes a file, and its directory if that is missing.
  /// @param file Path below the project.
  /// @param text The whole new content.
  void write(const fs::path& file, std::string_view text) const {
    const fs::path path = dir_.path / file;
    fs::create_directories(path.parent_path());
    std::ofstream(path) << text;
  }

private:
  TempDir dir_;
  fs::path before_;
};

/// @brief Evaluates @p line and asserts exit code 0, reporting captured streams on failure.
void eval_ok(tulia::driver::ReplSession& repl, std::string_view line, std::ostringstream& out,
             std::ostringstream& err) {
  const int rc = repl.eval_line(line, out, err);
  INFO("line: " << line);
  INFO("out: " << out.str());
  INFO("err: " << err.str());
  REQUIRE(rc == 0);
}

} // namespace

TEST_CASE("REPL runs each line once and persists loop mutations and random consts",
          "[driver][repl]") {
  using tulia::driver::ReplSession;

  ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  // Printing happens once, not replayed on later lines.
  REQUIRE(repl.eval_line("println(\"once\")", out, err) == 0);
  CHECK(err.str().empty());
  CHECK(out.str() == "once\n");

  out.str("");
  REQUIRE(repl.eval_line("var sum = 0;", out, err) == 0);
  REQUIRE(repl.eval_line("for n <- 1..5 { sum += n; }", out, err) == 0);
  REQUIRE(repl.eval_line("sum", out, err) == 0);
  CHECK(err.str().empty());
  CHECK(out.str() == "10 : i64\n");

  // Side effect appending to a file happens exactly once.
  const TempDir dir("side_effect");
  const fs::path log_file = dir.path / "log.txt";
  out.str("");
  eval_ok(repl, "import \"std/fs\";", out, err);
  eval_ok(repl, "var counter = 0;", out, err);
  eval_ok(repl, "fun bump() -> i64 { return 1; }", out, err);
  eval_ok(repl,
          std::string(R"(var fh = fs.File.open_append(")") + log_file.string() +
              R"(").expect("open"); _ = fh.write_str("x");)",
          out, err);
  eval_ok(repl, "counter += bump();", out, err);
  eval_ok(repl, "counter", out, err);
  CHECK(err.str().empty());
  CHECK(out.str() == "1 : i64\n");

  std::ifstream ifs(log_file);
  const std::string content((std::istreambuf_iterator<char>(ifs)),
                            std::istreambuf_iterator<char>());
  CHECK(content == "x");

  // Runtime const computed from random bytes stays constant across subsequent lines.
  out.str("");
  REQUIRE(repl.eval_line("import \"std/crypto\";", out, err) == 0);
  REQUIRE(repl.eval_line("fun rand_u64() -> u64 { var b: [8]u8; crypto.random_bytes(b[..]); "
                         "return b[0] as u64 + b[1] as u64 * 256; }",
                         out, err) == 0);
  REQUIRE(repl.eval_line("const key = rand_u64();", out, err) == 0);
  REQUIRE(repl.eval_line("key", out, err) == 0);
  const std::string first_val = out.str();
  out.str("");
  REQUIRE(repl.eval_line("key", out, err) == 0);
  CHECK(out.str() == first_val);
  CHECK(err.str().empty());
}

TEST_CASE("REPL tracks moves, bare String/Vec borrows, shadowing, and reverse-order destructors",
          "[driver][repl]") {
  using tulia::driver::ReplSession;

  ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  // Bare String and Vec display borrows without consuming.
  eval_ok(repl, "import \"std/collections\";", out, err);
  eval_ok(repl, "var s = String(\"hello\");", out, err);
  eval_ok(repl, "s", out, err);
  CHECK(err.str().empty());
  CHECK(out.str() == "String(\"hello\") : String\n");

  // Still usable after bare display!
  out.str("");
  eval_ok(repl, "s.len()", out, err);
  CHECK(out.str() == "5 : usize\n");

  out.str("");
  eval_ok(repl, "var v = collections.Vec![i64]();", out, err);
  eval_ok(repl, "v.push(10); v.push(20);", out, err);
  eval_ok(repl, "v", out, err);
  CHECK(err.str().empty());
  CHECK(out.str().contains("10"));
  CHECK(out.str().contains("20"));
  out.str("");
  eval_ok(repl, "v.len()", out, err);
  CHECK(out.str() == "2 : usize\n");

  // Compile error attempting move leaves variable unmoved and intact.
  err.str("");
  CHECK(repl.eval_line("const bad: i64 = move s;", out, err) == 1);
  CHECK(err.str().contains("S0010"));
  out.str("");
  err.str("");
  eval_ok(repl, "s", out, err);
  CHECK(err.str().empty());
  CHECK(out.str() == "String(\"hello\") : String\n");

  // Valid move marks `s` moved so later lines fail with S0012.
  out.str("");
  eval_ok(repl, "const w = move s;", out, err);
  CHECK(err.str().empty());
  CHECK(repl.eval_line("s", out, err) == 1);
  CHECK(err.str().contains("S0012"));
  out.str("");
  err.str("");
  eval_ok(repl, "w", out, err);
  CHECK(out.str() == "String(\"hello\") : String\n");

  // Shadowing with another type and reverse-order destructors on @reset.
  out.str("");
  err.str("");
  eval_ok(repl,
          "struct Dropper { id: i64; fun drop(self: *mut Self) { "
          "println(f\"drop {self.id}\"); } }",
          out, err);
  eval_ok(repl, "const d = Dropper.{ id: 1 };", out, err);
  eval_ok(repl, "const d = Dropper.{ id: 2 };", out, err);
  eval_ok(repl, "const d = 99;", out, err);
  eval_ok(repl, "d", out, err);
  CHECK(out.str() == "99 : i64\n");

  out.str("");
  eval_ok(repl, "@reset", out, err);
  const std::string reset_out = out.str();
  const auto pos2 = reset_out.find("drop 2");
  const auto pos1 = reset_out.find("drop 1");
  REQUIRE(pos2 != std::string::npos);
  REQUIRE(pos1 != std::string::npos);
  CHECK(pos2 < pos1);
}

TEST_CASE("REPL supports closures, generic functions, and opaque non-formattable values",
          "[driver][repl]") {
  using tulia::driver::ReplSession;

  ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  REQUIRE(repl.eval_line("const base = 10;", out, err) == 0);
  REQUIRE(repl.eval_line("const add_base = fun(x: i64) -> i64 { return x + base; };", out, err) ==
          0);
  REQUIRE(repl.eval_line("add_base(5)", out, err) == 0);
  CHECK(err.str().empty());
  CHECK(out.str() == "15 : i64\n");

  out.str("");
  REQUIRE(repl.eval_line("fun id![T](x: T) -> T { return x; }", out, err) == 0);
  REQUIRE(repl.eval_line("id(42)", out, err) == 0);
  CHECK(out.str() == "42 : i64\n");

  // Opaque / non-formattable type (`std/fs.File`) displays cleanly without moving it.
  const TempDir dir("opaque");
  const fs::path fpath = dir.path / "data.txt";
  {
    std::ofstream ofs(fpath);
    ofs << "abc";
  }
  out.str("");
  err.str("");
  eval_ok(repl, "import \"std/fs\";", out, err);
  eval_ok(repl,
          std::string(R"(const f = fs.File.open(")") + fpath.string() + R"(").expect("open");)",
          out, err);
  eval_ok(repl, "f", out, err);
  CHECK(err.str().empty());
  CHECK(out.str().contains("File"));
}

TEST_CASE("REPL refuses escaping references while accepting static str and in-line refs",
          "[driver][repl]") {
  using tulia::driver::ReplSession;

  ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  // Static str literal is accepted across lines.
  REQUIRE(repl.eval_line("const name = \"Ada\";", out, err) == 0);
  REQUIRE(repl.eval_line("name", out, err) == 0);
  CHECK(err.str().empty());
  CHECK(out.str() == "\"Ada\" : str\n");

  // Reference used within one line is accepted.
  out.str("");
  REQUIRE(repl.eval_line("const arr = [1, 2, 3];", out, err) == 0);
  REQUIRE(repl.eval_line("var total = 0; { const p = arr[0].&; total = p.*; }", out, err) == 0);
  REQUIRE(repl.eval_line("total", out, err) == 0);
  CHECK(out.str() == "1 : i64\n");

  // Escaping pointer is refused with S0041 and hint.
  err.str("");
  CHECK(repl.eval_line("const first = arr[0].&;", out, err) == 1);
  CHECK(err.str().contains("S0041"));
  CHECK(err.str().contains("first"));
  CHECK(err.str().contains(".dup()"));

  // Escaping str view of a String is refused.
  err.str("");
  eval_ok(repl, "const owned = String(\"hi\");", out, err);
  CHECK(repl.eval_line("const view: str = owned as str;", out, err) == 1);
  CHECK(err.str().contains("S0041"));
  CHECK(err.str().contains("view"));
}

TEST_CASE("REPL @ commands, chaining, labels, typo hints, and legacy : migration hints",
          "[driver][repl]") {
  using tulia::driver::ReplSession;

  ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  // Labeled loop works at start of line now that `:` commands are removed.
  REQUIRE(repl.eval_line("var hit = 0;", out, err) == 0);
  REQUIRE(repl.eval_line(":outer for n <- 0..5 { if n == 3 { hit = n; break :outer; } }", out,
                         err) == 0);
  REQUIRE(repl.eval_line("hit", out, err) == 0);
  CHECK(err.str().empty());
  CHECK(out.str() == "3 : i64\n");

  // Legacy `:` commands give migration hints.
  err.str("");
  CHECK(repl.eval_line(":help", out, err) == 1);
  CHECK(err.str().contains("@help"));
  err.str("");
  CHECK(repl.eval_line(":quit", out, err) == 1);
  CHECK(err.str().contains("@quit"));

  // Typo suggestion on unknown `@` command.
  err.str("");
  CHECK(repl.eval_line("@hlep", out, err) == 1);
  CHECK(err.str().contains("@help"));

  // @vars lists live variables.
  out.str("");
  err.str("");
  REQUIRE(repl.eval_line("@vars", out, err) == 0);
  CHECK(out.str().contains("var hit: i64"));

  // @type never executes side effects.
  out.str("");
  err.str("");
  REQUIRE(repl.eval_line("fun noisy() -> i64 { println(\"NOISE\"); return 7; }", out, err) == 0);
  REQUIRE(repl.eval_line("@type noisy()", out, err) == 0);
  CHECK(out.str() == "i64\n");
  CHECK_FALSE(out.str().contains("NOISE"));

  // @load with quoted path and chaining; compile error rolls back @load.
  const TempDir dir("load");
  const fs::path good_file = dir.path / "my shapes.tul";
  {
    std::ofstream ofs(good_file);
    ofs << "fun triple(x: i64) -> i64 { return x * 3; }\n";
  }
  out.str("");
  err.str("");
  CHECK(repl.eval_line("@load \"" + good_file.string() + "\"; triple(\"bad\")", out, err) == 1);
  CHECK(err.str().contains("S0010"));
  // Because the chained statement failed, `triple` was NOT loaded.
  err.str("");
  CHECK(repl.eval_line("triple(4)", out, err) == 1);
  CHECK(err.str().contains("S0006"));

  // Now chain valid @load + call.
  out.str("");
  err.str("");
  REQUIRE(repl.eval_line("@load \"" + good_file.string() + "\"; triple(4)", out, err) == 0);
  CHECK(out.str().contains("12 : i64"));

  // Bare `exit` evaluates variable `exit` when one is declared.
  out.str("");
  err.str("");
  REQUIRE(repl.eval_line("const exit = 77;", out, err) == 0);
  REQUIRE(repl.eval_line("exit", out, err) == 0);
  CHECK(out.str() == "77 : i64\n");
}

TEST_CASE("REPL diagnostics show only user input and scope unused-name warnings properly",
          "[driver][repl]") {
  using tulia::driver::ReplSession;

  ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  // Input 1 error: shows `input 1`, never wrapper code.
  CHECK(repl.eval_line("const x: i64 = \"no\";", out, err) == 1);
  CHECK(err.str().contains("input 1"));
  CHECK_FALSE(err.str().contains("__repl_line_"));

  // Advance to input 2 and check multi-line error span.
  err.str("");
  REQUIRE(repl.eval_line("var a = 1;", out, err) == 0);
  CHECK(err.str().empty()); // No W0001 on top-level REPL binding!

  CHECK(repl.eval_line("var b = 1;\nconst bad: i64 = \"two\";", out, err) == 1);
  CHECK(err.str().contains("input 2:2:"));
  CHECK_FALSE(err.str().contains("__repl_line_"));

  // Unused local inside a REPL function body STILL emits W0001.
  err.str("");
  REQUIRE(repl.eval_line("fun f() -> i64 {\n    const unused_local = 5;\n    return 1;\n}", out,
                         err) == 0);
  CHECK(err.str().contains("W0001"));
  CHECK(err.str().contains("unused_local"));
}

TEST_CASE("REPL recovers from SIGKILL, process.exit, and traps while preserving decls and consts",
          "[driver][repl]") {
  using tulia::driver::ReplSession;

  ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  REQUIRE(repl.eval_line("import \"std/process\";", out, err) == 0);
  REQUIRE(repl.eval_line("const LIMIT = 10;", out, err) == 0);
  REQUIRE(repl.eval_line("fun add_limit(x: i64) -> i64 { return x + LIMIT; }", out, err) == 0);
  REQUIRE(repl.eval_line("var live_x = 42;", out, err) == 0);
  const pid_t first_pid = repl.session_pid();
  REQUIRE(first_pid > 0);

  // External SIGKILL: next line detects death, clears runtime vars, restarts with decls/consts.
  REQUIRE(::kill(first_pid, SIGKILL) == 0);
  // Give the kernel a moment to terminate the child.
  usleep(50000);
  out.str("");
  err.str("");
  REQUIRE(repl.eval_line("add_limit(5)", out, err) == 0);
  CHECK(err.str().contains("signal"));
  CHECK(err.str().contains("cleared variables: live_x"));
  CHECK(out.str() == "15 : i64\n");
  CHECK(repl.session_pid() != first_pid);

  // Clean process.exit(0): reported distinctly from signal/trap and session restarts.
  out.str("");
  err.str("");
  REQUIRE(repl.eval_line("var temp_y = 9;", out, err) == 0);
  CHECK(repl.eval_line("process.exit(0);", out, err) == 1);
  CHECK(err.str().contains("exited with status 0"));
  CHECK(err.str().contains("cleared variables: temp_y"));

  out.str("");
  err.str("");
  REQUIRE(repl.eval_line("add_limit(20)", out, err) == 0);
  CHECK(out.str() == "30 : i64\n");

  // Trap (panic) kills session cleanly and restarts preserving decls/compile-time consts.
  out.str("");
  err.str("");
  CHECK(repl.eval_line("panic(\"boom\");", out, err) == 1);
  CHECK(err.str().contains("trapped"));
  out.str("");
  err.str("");
  REQUIRE(repl.eval_line("add_limit(1)", out, err) == 0);
  CHECK(out.str() == "11 : i64\n");
}

TEST_CASE("REPL piped stdin has no prompt and session stdin reads EOF immediately",
          "[driver][repl]") {
  using tulia::driver::ReplSession;

  ReplSession repl;
  std::istringstream in("1 + 2\nvar x = 5;\nx * 2\n");
  std::ostringstream out;
  std::ostringstream err;

  REQUIRE(repl.run(in, out, err, /*interactive=*/false) == 0);
  CHECK(err.str().empty());
  CHECK(out.str() == "3 : i64\n10 : i64\n");
  CHECK_FALSE(out.str().contains("> "));

  // Session stdin is redirected to /dev/null so reading stdin returns EOF immediately.
  out.str("");
  err.str("");
  ReplSession repl2;
  eval_ok(repl2, "import \"std/io\";", out, err);
  eval_ok(repl2, "var si = io.stdin(); var buf: [8]u8;", out, err);
  eval_ok(repl2, "si.read(buf[..]).expect(\"read\")", out, err);
  CHECK(err.str().empty());
  CHECK(out.str() == "0 : usize\n");
}

TEST_CASE("REPL imports std/math and local @self modules", "[driver][repl]") {
  using tulia::driver::ReplSession;
  const Project project("self_import");
  project.write("helper/helper.tul", "pub fun triple(x: i64) -> i64 { return x * 3; }\n");

  ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  eval_ok(repl, "import \"std/math\";", out, err);
  eval_ok(repl, "import \"@self/helper\";", out, err);
  out.str("");
  err.str("");
  REQUIRE(repl.eval_line("helper.triple(math.PI as i64)", out, err) == 0);
  CHECK(err.str().empty());
  CHECK(out.str() == "9 : i64\n");

  // The type of a session variable names its module.
  project.write("helper/pair.tul", "pub struct Pair { pub a: i64; pub b: i64; }\n");
  REQUIRE(repl.eval_line("@reset", out, err) == 0);
  eval_ok(repl, "import \"@self/helper\";", out, err);
  eval_ok(repl, "import \"std/collections\";", out, err);
  eval_ok(repl, "var pairs = collections.Vec![helper.Pair]();", out, err);
  eval_ok(repl, "pairs.push(helper.Pair.{ a: 1, b: 2 });", out, err);
  out.str("");
  eval_ok(repl, "pairs[0].b", out, err);
  CHECK(out.str() == "2 : i64\n");

  // Legacy dot syntax is rejected in the REPL too.
  out.str("");
  err.str("");
  CHECK(repl.eval_line("import std.math;", out, err) != 0);
}

TEST_CASE("REPL reloads a module when one of its imports changed", "[driver][repl]") {
  const Project project("changed_import");
  // `outer` reaches `inner` only through `middle`, whose source stays the same too.
  project.write("inner/inner.tul", "pub struct P { pub y: i64; }\n"
                                   "pub const K: i64 = 1;\n"
                                   "pub fun make() -> P { return P.{ y: 9 }; }\n");
  project.write("middle/middle.tul", "import \"@self/inner\";\n"
                                     "pub struct Box { pub p: inner.P; }\n"
                                     "pub fun make() -> Box { return Box.{ p: inner.make() }; }\n"
                                     "pub fun k() -> i64 { return inner.K; }\n");
  project.write("outer/outer.tul", "import \"@self/middle\";\n"
                                   "pub fun y(b: middle.Box) -> i64 { return b.p.y; }\n");

  tulia::driver::ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;
  const auto call = [&] {
    out.str("");
    eval_ok(repl, "outer.y(middle.make())", out, err);
    eval_ok(repl, "middle.k()", out, err);
  };
  eval_ok(repl, R"(import "@self/middle"; import "@self/outer";)", out, err);
  call();
  CHECK(out.str() == "9 : i64\n1 : i64\n");

  project.write("inner/inner.tul", "pub struct P { pub z: i64; pub y: i64; }\n"
                                   "pub const K: i64 = 100;\n"
                                   "pub fun make() -> P { return P.{ z: 8, y: 9 }; }\n");
  SECTION("with '@reload'") {
    eval_ok(repl, "@reload", out, err);
  }
  SECTION("with '@reset'") {
    eval_ok(repl, "@reset", out, err);
    eval_ok(repl, R"(import "@self/middle"; import "@self/outer";)", out, err);
  }
  call();
  CHECK(out.str() == "9 : i64\n100 : i64\n");
}

TEST_CASE("REPL keeps its copy of a module until '@reload'", "[driver][repl]") {
  const Project project("reload");
  project.write("shapes/shapes.tul", "pub struct P { pub x: i64; }\n"
                                     "pub const K: i64 = 1;\n"
                                     "pub fun f() -> i64 { return 10; }\n");
  project.write("other/other.tul", "pub struct Q { pub n: i64; }\n");

  tulia::driver::ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;
  eval_ok(repl, "import \"@self/shapes\";", out, err);
  eval_ok(repl, "import \"@self/other\";", out, err);
  eval_ok(repl, "struct Pair { a: shapes.P; }", out, err);
  eval_ok(repl, "fun twice() -> i64 { return shapes.f() * 2; }", out, err);
  eval_ok(repl, "fun plain() -> i64 { return 5; }", out, err);
  eval_ok(repl, "var p = shapes.P.{ x: 1 };", out, err);
  eval_ok(repl, "var pair = Pair.{ a: shapes.P.{ x: 2 } };", out, err);
  eval_ok(repl, "var q = other.Q.{ n: 3 };", out, err);
  eval_ok(repl, "var n = shapes.f();", out, err);
  eval_ok(repl, "var old = fun() -> i64 { return shapes.f(); };", out, err);

  project.write("shapes/shapes.tul", "pub struct P { pub y: [64]i64; pub x: i64; }\n"
                                     "pub const K: i64 = 2;\n"
                                     "pub fun f() -> i64 { return 20; }\n");
  out.str("");
  eval_ok(repl, "p.x + shapes.K", out, err);
  CHECK(out.str() == "note: '@self/shapes' changed on disk; '@reload' uses the new version\n"
                     "2 : i64\n");
  out.str("");
  eval_ok(repl, "twice()", out, err);
  CHECK(out.str() == "20 : i64\n");

  out.str("");
  eval_ok(repl, "@reload", out, err);
  CHECK(out.str() == "reloaded: @self/shapes\ncleared variables: p, pair\n");
  out.str("");
  eval_ok(repl, "twice() + shapes.K", out, err);
  eval_ok(repl, "q.n + n + plain()", out, err);
  // A closure keeps the code that it was made with.
  eval_ok(repl, "old()", out, err);
  eval_ok(repl, "(Pair.{ a: shapes.P.{ y: [7; 64], x: 8 } }).a.y[63]", out, err);
  CHECK(out.str() == "42 : i64\n18 : i64\n10 : i64\n7 : i64\n");
  CHECK(repl.eval_line("p", out, err) != 0);

  out.str("");
  eval_ok(repl, "@reload", out, err);
  CHECK(out.str() == "nothing changed\n");

  // The new code is also the one that a restarted session gets.
  CHECK(repl.eval_line("panic(\"stop\");", out, err) != 0);
  out.str("");
  eval_ok(repl, "twice()", out, err);
  CHECK(out.str() == "40 : i64\n");

  project.write("shapes/shapes.tul", "pub fun f() -> i64 { return 30; }\n");
  out.str("");
  eval_ok(repl, "@reload; shapes.f()", out, err);
  CHECK(out.str().starts_with("reloaded: @self/shapes\ninvalidated: Pair (S"));
  CHECK(out.str().ends_with("\n30 : i64\n"));
}

TEST_CASE("REPL stays as it is when a module to reload has an error", "[driver][repl]") {
  const Project project("reload_error");
  project.write("util/util.tul", "pub fun f() -> i64 { return 1; }\n");

  tulia::driver::ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;
  eval_ok(repl, "import \"@self/util\";", out, err);
  eval_ok(repl, "var n = util.f();", out, err);
  project.write("util/util.tul", "pub fun f() -> i64 { return missing; }\n");
  CHECK(repl.eval_line("@reload", out, err) != 0);
  CHECK(err.str().contains("S0006"));
  CHECK(err.str().contains("nothing was reloaded"));
  eval_ok(repl, "n += util.f();", out, err);

  // Corrected, it can be loaded; the same goes for a module that is imported first.
  project.write("util/util.tul", "pub fun f() -> i64 { return 3; }\n");
  eval_ok(repl, "@reload", out, err);
  out.str("");
  eval_ok(repl, "n + util.f()", out, err);
  CHECK(out.str() == "5 : i64\n");
  project.write("late/late.tul", "pub fun f() -> i64 { return missing; }\n");
  CHECK(repl.eval_line("import \"@self/late\";", out, err) != 0);
  project.write("late/late.tul", "pub fun f() -> i64 { return 4; }\n");
  eval_ok(repl, "import \"@self/late\";", out, err);

  err.str("");
  CHECK(repl.eval_line("@vars; @reload", out, err) != 0);
  CHECK(err.str().contains("first command"));
}

TEST_CASE("REPL goes on after the folder of a module was renamed", "[driver][repl]") {
  const Project project("renamed");
  project.write("util/util.tul", "pub fun f() -> i64 { return 1; }\n"
                                 "pub struct P { pub x: i64; }\n");

  tulia::driver::ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;
  eval_ok(repl, "import \"@self/util\";", out, err);
  eval_ok(repl, "fun g() -> i64 { return util.f() + 1; }", out, err);
  eval_ok(repl, "var p = util.P.{ x: 1 };", out, err);
  eval_ok(repl, "var n = 7;", out, err);

  fs::rename("util", "tools");
  out.str("");
  eval_ok(repl, "g() + p.x", out, err);
  CHECK(out.str() == "note: the files of '@self/util' are gone; the session keeps its copy until "
                     "'@reload'\n3 : i64\n");
  // Two modules cannot have one name; the earlier import is quoted.
  err.str("");
  CHECK(repl.eval_line("import \"@self/tools\" as util;", out, err) != 0);
  CHECK(err.str().contains("S0001"));
  CHECK(err.str().contains("in an earlier input: import \"@self/util\";"));

  out.str("");
  eval_ok(repl, "@reload", out, err);
  CHECK(out.str().starts_with("dropped 'import \"@self/util\";': "));
  CHECK(out.str().contains("cleared variables: p\n"));
  CHECK(out.str().contains("invalidated: g ("));
  out.str("");
  eval_ok(repl, "import \"@self/tools\" as util;", out, err);
  eval_ok(repl, "g() + n", out, err);
  CHECK(out.str() == "restored: g\n9 : i64\n");
}

TEST_CASE("REPL does not take an old value in an Any for one of the new type", "[driver][repl]") {
  const Project project("old_any");
  project.write("util/util.tul", "pub struct P { pub x: i64; }\n");

  tulia::driver::ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;
  eval_ok(repl, "import \"@self/util\";", out, err);
  eval_ok(repl, "struct S { x: i64; }", out, err);
  // No variable can hold an `Any`, but a closure with the old code can make one.
  eval_ok(repl, "var a = fun() -> Any { return util.P.{ x: 1 }; };", out, err);
  eval_ok(repl, "var b = fun() -> Any { return S.{ x: 2 }; };", out, err);
  eval_ok(repl,
          "fun look(a: Any) -> i64 { return match a { p: util.P => p.x, s: S => s.x, _ => -1 }; }",
          out, err);
  out.str("");
  eval_ok(repl, "(look(a()), look(b()))", out, err);
  CHECK(out.str().starts_with("(1, 2)"));

  project.write("util/util.tul", "pub struct P { pub more: [64]i64; pub x: i64; }\n");
  eval_ok(repl, "@reload", out, err);
  eval_ok(repl, "struct S { more: [64]i64; x: i64; }", out, err);
  out.str("");
  eval_ok(repl, "(look(a()), look(b()))", out, err);
  CHECK(out.str().starts_with("(-1, -1)"));
}

TEST_CASE("REPL tells a type from a package of the same name", "[driver][repl]") {
  const Project project("package_type");
  project.write("tulia.toml", "[package]\nname = \"rooted\"\n[dependencies]\nacme = \"1.0.0\"\n");
  project.write("tulia.lock", "version = 1\n[[package]]\nname = \"acme\"\nversion = \"1.0.0\"\n"
                              "root = \"vendor/acme\"\ndeps = []\n");
  project.write("src/app.tul", "pub fun unused() {}\n");
  project.write("vendor/acme/lib.tul", "pub fun f() -> i64 { return 1; }\n");

  tulia::driver::ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;
  eval_ok(repl, "import \"acme\" as tools;", out, err);
  eval_ok(repl, "struct acme { n: i64; fun f() -> i64 { return 2; } }", out, err);
  eval_ok(repl, "var a = acme.{ n: 3 };", out, err);
  out.str("");
  eval_ok(repl, "a.n + acme.f() * 10 + tools.f() * 100", out, err);
  eval_ok(repl, "@vars", out, err);
  CHECK(out.str() == "123 : i64\nvar a: acme\n");
  // The compiler's own name of the type is not shown.
  CHECK(repl.eval_line("a.missing", out, err) != 0);
  CHECK(repl.eval_line("acme.{ m: 1 };", out, err) != 0);
  CHECK(repl.eval_line("acme.missing();", out, err) != 0);
  CHECK(err.str().contains("'acme'"));
  CHECK_FALSE(err.str().contains("#acme"));
}

TEST_CASE("REPL looks modules up from another root", "[driver][repl]") {
  const Project project("root");
  project.write("lib/util/util.tul", "pub fun f() -> i64 { return 6; }\n");
  tulia::driver::ReplSession repl(nullptr, {}, {}, tulia::support::kDefaultFileSizeLimit, "lib");
  std::ostringstream out;
  std::ostringstream err;
  eval_ok(repl, "import \"@self/util\";", out, err);
  eval_ok(repl, "util.f()", out, err);
  CHECK(out.str() == "6 : i64\n");
}

TEST_CASE("REPL keeps variables whose type comes from the root of a package", "[driver][repl]") {
  const Project project("package_root");
  project.write("tulia.toml", "[package]\nname = \"rooted\"\n"
                              "[dependencies]\nacme-lib = \"1.0.0\"\nplain = \"1.0.0\"\n");
  project.write("tulia.lock", "version = 1\n"
                              "[[package]]\nname = \"acme-lib\"\nversion = \"1.0.0\"\n"
                              "root = \"vendor/acme-lib\"\ndeps = []\n"
                              "[[package]]\nname = \"plain\"\nversion = \"1.0.0\"\n"
                              "root = \"vendor/plain\"\ndeps = []\n");
  project.write("src/app.tul", "pub struct T { pub n: i64; }\n");
  project.write("vendor/acme-lib/lib.tul", "pub struct S { pub n: i64; }\n");
  project.write("vendor/plain/plain.tul", "pub struct Q { pub n: i64; }\n");

  tulia::driver::ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;
  eval_ok(repl, "import \"std/collections\";", out, err);
  eval_ok(repl, "import \"@self\" as app;", out, err);
  eval_ok(repl, "import \"acme-lib\" as acme;", out, err);
  // The name of one package, given to another.
  eval_ok(repl, "import \"plain\" as other;", out, err);
  eval_ok(repl, "var t = app.T.{ n: 4 };", out, err);
  eval_ok(repl, "var s = acme.S.{ n: 5 };", out, err);
  eval_ok(repl, "var q = other.Q.{ n: 6 };", out, err);
  eval_ok(repl, "var all = collections.Vec![app.T]();", out, err);
  eval_ok(repl, "all.push(app.T.{ n: 7 });", out, err);
  eval_ok(repl, "var add = fun(a: app.T, b: acme.S) -> i64 { return a.n - b.n; };", out, err);
  out.str("");
  eval_ok(repl, "t.n + s.n + q.n + all[0].n", out, err);
  eval_ok(repl, "add(app.T.{ n: 9 }, acme.S.{ n: 1 })", out, err);
  eval_ok(repl, "1 + 1", out, err);
  CHECK(out.str() == "22 : i64\n8 : i64\n2 : i64\n");
}
