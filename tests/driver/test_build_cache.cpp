/// @file
/// @brief Builds compile only the modules whose code may have changed.

#include "../support/temp_dir.hpp"
#include "build_cache.hpp"
#include "processors.hpp"

#include "tulia/codegen/target_cpu.hpp"
#include "tulia/driver/driver.hpp"
#include "tulia/module/manifest.hpp"
#include "tulia/support/logger.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace tulia::driver;
using tulia::driver_tests::kPlainProcessor;
using tulia::driver_tests::kWideProcessor;

namespace {

namespace fs = std::filesystem;

/// @brief What one build did.
struct Built {
  int status = 0;                 ///< Exit status of the build.
  std::set<std::string> compiled; ///< Modules translated again.
  std::set<std::string> reused;   ///< Modules taken from the cache.
};

/// @brief Writes a file, replacing what was there.
/// @param path The file.
/// @param text Its new contents.
void write(const fs::path& path, const std::string& text) {
  std::ofstream(path) << text;
}

/// @brief Reads a file.
/// @param path The file.
/// @return Its bytes.
std::string contents(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

/// @brief Builds the program of @p dir with the cache in @p cache.
/// @param dir Directory of `main.tul`.
/// @param debug_info Whether to build with `-g`, an option that changes code.
/// @param command `build`, or `run`, which runs the program instead.
/// @param level Optimisation level.
/// @return Status, and the modules compiled and reused.
Built build(const fs::path& dir, bool debug_info = false, Command command = Command::Build,
            tulia::codegen::OptLevel level = tulia::codegen::OptLevel::O0) {
  DriverOptions opts;
  opts.command = command;
  opts.allow_unused = true; // Not what these tests are about.
  opts.opt_level = level;
  opts.input_files = {(dir / "main.tul").string()};
  opts.output_path = (dir / "program").string();
  opts.emit_debug_info = debug_info;
  opts.log_level = tulia::support::LogLevel::Info;
  opts.log_categories = tulia::support::LogCategory::Driver;
  Driver driver(opts);
  std::istringstream in;
  std::ostringstream out;
  std::ostringstream err;
  std::ostringstream log;
  Built built;
  built.status = driver.run(in, out, err, &log);
  std::istringstream lines(log.str());
  for (std::string line; std::getline(lines, line);) {
    for (const auto& [word, into] : {std::pair{std::string("] compiled "), &built.compiled},
                                     std::pair{std::string("] reused "), &built.reused}}) {
      if (const auto at = line.find(word); at != std::string::npos)
        into->insert(line.substr(at + word.size()));
    }
  }
  return built;
}

/// @brief Runs the program that build() made.
/// @param dir Directory of the program.
/// @return Its exit status.
int run(const fs::path& dir) {
  const int rc = std::system((dir / "program").string().c_str());
  return WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
}

/// @brief Does `tulia run` in a process of its own, as an optimised program replaces the process
///        that starts it.
/// @param dir Directory of the program.
/// @param level Optimisation level.
/// @return Exit status of the program.
int run_apart(const fs::path& dir, tulia::codegen::OptLevel level) {
  const pid_t child = ::fork();
  if (child == 0)
    ::_exit(build(dir, false, Command::Run, level).status);
  int status = 0;
  if (child < 0 || ::waitpid(child, &status, 0) != child)
    return -1;
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

} // namespace

TEST_CASE("A build translates only what may have changed", "[driver][build]") {
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_build_cache_test");
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir / "shapes", ec);
  ::setenv("TULIA_CACHE_DIR", (dir / "cache").c_str(), 1);
  write(dir / "tulia.toml", "[package]\nname = \"demo\"\n");
  write(dir / "shapes/area.tul", "pub fun area(w: i64, h: i64) -> i64 { return w * h; }\n");
  write(dir / "main.tul", "import \"@self/shapes\";\n"
                          "fun main() -> i64 { return shapes.area(3, 4); }\n");

  const Built first = build(dir);
  REQUIRE(first.status == 0);
  CHECK(first.compiled.contains("@self/shapes"));
  CHECK(first.compiled.contains("std/core"));
  CHECK(first.reused.empty());
  CHECK(run(dir) == 12);

  // Nothing changed: every module comes from the cache.
  const Built same = build(dir);
  CHECK(same.compiled.empty());
  CHECK(same.reused == first.compiled);

  // A changed body translates its module, and what imports it.
  write(dir / "shapes/area.tul", "pub fun area(w: i64, h: i64) -> i64 { return w * h + 1; }\n");
  const Built body = build(dir);
  CHECK(body.compiled == std::set<std::string>{"@self/shapes"});
  CHECK(body.reused.contains("std/core"));
  CHECK(run(dir) == 13);

  // So does a comment, since messages name lines.
  write(dir / "shapes/area.tul", "// Area of a rectangle.\n"
                                 "pub fun area(w: i64, h: i64) -> i64 { return w * h + 1; }\n");
  CHECK(build(dir).compiled == std::set<std::string>{"@self/shapes"});

  // An option that changes code translates everything.
  const Built option = build(dir, true);
  CHECK(option.compiled == first.compiled);
  CHECK(run(dir) == 13);

  // A cut-off object is made again, not linked.
  for (const auto& entry : fs::recursive_directory_iterator(dir / "cache"))
    if (entry.is_regular_file())
      fs::resize_file(entry.path(), 2);
  const Built damaged = build(dir);
  CHECK(damaged.compiled == first.compiled);
  CHECK(run(dir) == 13);

  // Wherever it was cut.
  for (const auto& entry : fs::recursive_directory_iterator(dir / "cache"))
    if (entry.is_regular_file())
      fs::resize_file(entry.path(), entry.file_size() / 2);
  CHECK(build(dir).compiled == first.compiled);
  CHECK(run(dir) == 13);

  // `tulia cache --clean` empties the cache.
  DriverOptions clean;
  clean.command = Command::Cache;
  clean.cache_clean = true;
  std::istringstream in;
  std::ostringstream out;
  std::ostringstream err;
  CHECK(Driver(clean).run(in, out, err) == 0);
  CHECK(err.str().empty());
  for (const auto& entry : fs::recursive_directory_iterator(dir / "cache"))
    CHECK_FALSE(entry.is_regular_file());
  CHECK(build(dir).compiled == first.compiled);

  ::unsetenv("TULIA_CACHE_DIR");
  fs::remove_all(dir, ec);
}

TEST_CASE("cache takes no files, and one of --clean and --trim", "[driver][cli]") {
  std::vector<const char*> right{"tulia", "cache", "--clean"};
  CHECK(parse_cli_args(3, right.data()).has_value());
  std::vector<const char*> args{"tulia", "cache", "main.tul"};
  const auto wrong = parse_cli_args(3, args.data());
  REQUIRE_FALSE(wrong.has_value());
  CHECK(wrong.error().contains("takes no files"));
  std::vector<const char*> both{"tulia", "cache", "--clean", "--trim"};
  const auto twice = parse_cli_args(4, both.data());
  REQUIRE_FALSE(twice.has_value());
  CHECK(twice.error().contains("exclude each other"));
}

TEST_CASE("Trimming removes the objects used longest ago", "[driver][build]") {
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_cache_trim");
  const fs::path objects = dir / "objects" / "ab";
  fs::create_directories(objects);
  const auto now = fs::file_time_type::clock::now();
  const auto object = [&](const std::string& name, int minutes_ago) {
    const fs::path path = objects / name;
    std::ofstream(path) << std::string(100, 'x');
    fs::last_write_time(path, now - std::chrono::minutes(minutes_ago));
    return path;
  };
  const fs::path oldest = object("oldest.o", 30);
  const fs::path newest = object("newest.o", 1);
  const fs::path middle = object("middle.o", 20);

  trim_cache(dir, 300, {});
  CHECK(fs::exists(oldest));
  trim_cache(dir, 200, {});
  CHECK_FALSE(fs::exists(oldest));
  CHECK(fs::exists(middle));
  // What is in use stays, so the next one goes.
  trim_cache(dir, 100, std::array{middle});
  CHECK(fs::exists(middle));
  CHECK_FALSE(fs::exists(newest));
  fs::remove_all(dir);
}

TEST_CASE("Sizes of the cache are read with binary units", "[driver][build]") {
  CHECK(parse_size("4096") == 4096U);
  CHECK(parse_size("512M") == 512ULL << 20U);
  CHECK(parse_size("2G") == 2ULL << 30U);
  CHECK_FALSE(parse_size("").has_value());
  CHECK_FALSE(parse_size("G").has_value());
  CHECK_FALSE(parse_size("2 G").has_value());
  CHECK_FALSE(parse_size("-1M").has_value());
  CHECK_FALSE(parse_size("2g").has_value());
}

TEST_CASE("Cache settings come from the option, the environment, then tulia.toml",
          "[driver][build]") {
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_cache_settings");
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  write(dir / "tulia.toml", "[package]\nname = \"demo\"\n[cache]\n"
                            "dir = \"build-cache\"\nlimit = \"64M\"\n");
  tulia::module::ModuleSearchConfig project;
  project.project_root = dir;
  project.manifest = *tulia::module::load_manifest_file(dir / "tulia.toml");
  const char* saved_dir = std::getenv("TULIA_CACHE_DIR");
  const std::string kept = saved_dir != nullptr ? saved_dir : "";
  ::unsetenv("TULIA_CACHE_DIR");
  ::unsetenv("TULIA_CACHE_LIMIT");

  const auto file = cache_settings("", "", project);
  REQUIRE(file.has_value());
  CHECK(file->directory == dir / "build-cache");
  CHECK(file->limit == 64ULL << 20U);

  ::setenv("TULIA_CACHE_DIR", (dir / "env").c_str(), 1);
  ::setenv("TULIA_CACHE_LIMIT", "1G", 1);
  const auto env = cache_settings("", "", project);
  CHECK(env->directory == dir / "env");
  CHECK(env->limit == 1ULL << 30U);

  const auto option = cache_settings((dir / "opt").string(), "2M", project);
  CHECK(option->directory == dir / "opt");
  CHECK(option->limit == 2ULL << 20U);

  const auto wrong = cache_settings("", "lots", project);
  REQUIRE_FALSE(wrong.has_value());
  CHECK(wrong.error().contains("lots"));

  ::unsetenv("TULIA_CACHE_LIMIT");
  if (kept.empty())
    ::unsetenv("TULIA_CACHE_DIR");
  else
    ::setenv("TULIA_CACHE_DIR", kept.c_str(), 1);
  fs::remove_all(dir, ec);
}

TEST_CASE("Programs that use different instances share the cache", "[driver][build]") {
  // A module's object must not depend on which instances of its generic types a program needs; once
  // it did, and the second program did not link.
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_build_cache_share");
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir / "one", ec);
  fs::create_directories(dir / "two", ec);
  ::setenv("TULIA_CACHE_DIR", (dir / "cache").c_str(), 1);
  write(dir / "one/main.tul", "fun main() -> i64 { return 4; }\n");
  write(dir / "two/main.tul", "import \"std/collections\";\n"
                              "import \"std/env\";\n"
                              "fun main() -> i64 {\n"
                              "    var names = collections.Vec![String]();\n"
                              "    names.push(String(env.arg(5).unwrap_or(\"ab\")));\n"
                              "    const all: [2]Any = [1, \"x\"];\n"
                              "    return (names.len() + all.len()) as i64;\n"
                              "}\n");
  for (int round = 0; round < 2; ++round) {
    REQUIRE(build(dir / "one").status == 0);
    CHECK(run(dir / "one") == 4);
    REQUIRE(build(dir / "two").status == 0);
    CHECK(run(dir / "two") == 3);
  }
  ::unsetenv("TULIA_CACHE_DIR");
  fs::remove_all(dir, ec);
}

TEST_CASE("check finds the same with and without what it kept of a package", "[driver][check]") {
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_check_cache");
  const fs::path package = dir / ".tulia/vendor/extpkg/src";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(package, ec);
  ::setenv("TULIA_CACHE_DIR", (dir / "cache").c_str(), 1);
  write(dir / "tulia.toml", "[package]\nname = \"demo\"\n\n[dependencies]\nextpkg = \"0.1.0\"\n");
  write(dir / "tulia.lock", "version = 1\n\n[[package]]\nname = \"extpkg\"\nversion = \"0.1.0\"\n"
                            "root = \".tulia/vendor/extpkg/src\"\ndeps = []\n");
  write(package / "ext.tul", "import \"std/core\";\n"
                             "pub fun counter() -> fun() -> i64 {\n"
                             "    const n = core.Rc(1);\n"
                             "    return fun[move n]() -> i64 { return n.*; };\n"
                             "}\n");
  const auto check = [&](const std::string& body) {
    write(dir / "main.tul", "import \"extpkg\";\nfun main() { " + body + " }\n");
    return build(dir, false, Command::Check).status;
  };
  // The type of the closure does not tell that it holds an `Rc`
  const std::string to_another_coroutine = "println(wait cor extpkg.counter()());";
  CHECK(check(to_another_coroutine) == 1);
  // Only a program without errors leaves something in the cache
  CHECK(check("println(extpkg.counter()());") == 0);
  CHECK(check(to_another_coroutine) == 1);

  ::unsetenv("TULIA_CACHE_DIR");
  fs::remove_all(dir, ec);
}

TEST_CASE("A changed body leaves the modules that import it alone", "[driver][build]") {
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_build_cache_iface");
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir / "shapes", ec);
  fs::create_directories(dir / "report", ec);
  ::setenv("TULIA_CACHE_DIR", (dir / "cache").c_str(), 1);
  write(dir / "tulia.toml", "[package]\nname = \"demo\"\n");
  const auto shapes = [&](const std::string& signature, const std::string& body) {
    write(dir / "shapes/area.tul", "pub fun area" + signature + " {\n" + body +
                                       "\n}\n"
                                       "pub fun same![T](x: T) -> T { return x; }\n");
  };
  shapes("(w: i64, h: i64) -> i64", "    return w * h;");
  write(dir / "report/report.tul",
        "import \"@self/shapes\";\n"
        "pub fun total() -> i64 { return shapes.area(3, 4) + shapes.same(1); }\n");
  write(dir / "main.tul", "import \"@self/report\";\n"
                          "fun main() -> i64 { return report.total(); }\n");
  REQUIRE(build(dir).status == 0);
  CHECK(run(dir) == 13);

  // A body: only its module.
  shapes("(w: i64, h: i64) -> i64", "    return w * h * 2;");
  CHECK(build(dir).compiled == std::set<std::string>{"@self/shapes"});
  CHECK(run(dir) == 25);

  // A body that gets longer moves the generic function below it, whose messages name lines: the
  // importer is translated too.
  shapes("(w: i64, h: i64) -> i64", "    const twice = w * h * 2;\n    return twice;");
  CHECK(build(dir).compiled == std::set<std::string>{"@self/shapes", "@self/report"});

  // A signature: the module and what imports it.
  shapes("(w: i64, h: i64, depth: i64 = 1) -> i64",
         "    const twice = w * h * 2;\n    return twice * depth;");
  CHECK(build(dir).compiled == std::set<std::string>{"@self/shapes", "@self/report"});
  CHECK(run(dir) == 25);

  // A body that starts to allocate changes how it is called.
  shapes("(w: i64, h: i64, depth: i64 = 1) -> i64",
         "    const text = f\"{w}\";\n    return text.len() as i64 * h * depth;");
  CHECK(build(dir).compiled == std::set<std::string>{"@self/shapes", "@self/report"});
  CHECK(run(dir) == 5); // "3".len() * 4 * 1, and 1

  // A loop makes it slow, which loops that call it have to know. Its text does not matter.
  shapes("(w: i64, h: i64, depth: i64 = 1) -> i64", "    return w * h * depth;\n");
  REQUIRE(build(dir).status == 0);
  shapes("(w: i64, h: i64, depth: i64 = 1) -> i64", "    return w * depth * h;\n");
  CHECK(build(dir).compiled == std::set<std::string>{"@self/shapes"});
  shapes("(w: i64, h: i64, depth: i64 = 1) -> i64",
         "    var a = 0; for i <- 0..h { a += w; } return a * depth;\n");
  CHECK(build(dir).compiled == std::set<std::string>{"@self/shapes", "@self/report"});
  CHECK(run(dir) == 13);

  ::unsetenv("TULIA_CACHE_DIR");
  fs::remove_all(dir, ec);
}

TEST_CASE("run and optimised builds reuse modules too", "[driver][build]") {
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_build_cache_run");
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir / "shapes", ec);
  ::setenv("TULIA_CACHE_DIR", (dir / "cache").c_str(), 1);
  write(dir / "tulia.toml", "[package]\nname = \"demo\"\n");
  write(dir / "shapes/area.tul", "pub fun area(w: i64, h: i64) -> i64 { return w * h; }\n");
  write(dir / "main.tul", "import \"@self/shapes\";\n"
                          "fun main() -> i64 { return shapes.area(3, 4); }\n");

  // `run`: the program's own module in the JIT, the others from the cache.
  const Built first = build(dir, false, Command::Run);
  CHECK(first.status == 12);
  CHECK(first.compiled.contains("@self/shapes"));
  const Built again = build(dir, false, Command::Run);
  CHECK(again.status == 12);
  CHECK(again.compiled.empty());
  CHECK(again.reused == first.compiled);

  // Optimised: bitcode, linked by ThinLTO, kept apart from objects.
  const auto o2 = tulia::codegen::OptLevel::O2;
  const Built opt = build(dir, false, Command::Build, o2);
  REQUIRE(opt.status == 0);
  CHECK(opt.compiled == first.compiled);
  CHECK(run(dir) == 12);
  write(dir / "main.tul", "import \"@self/shapes\";\n"
                          "fun main() -> i64 { return shapes.area(3, 5); }\n");
  const Built changed = build(dir, false, Command::Build, o2);
  CHECK(changed.compiled.empty());
  CHECK(changed.reused == first.compiled);
  CHECK(run(dir) == 15);

  ::unsetenv("TULIA_CACHE_DIR");
  fs::remove_all(dir, ec);
}

TEST_CASE("Runs with different options have an executable each", "[driver][build]") {
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_build_cache_options");
  std::error_code ec;
  fs::create_directories(dir, ec);
  ::setenv("TULIA_CACHE_DIR", (dir / "cache").c_str(), 1);
  write(dir / "tulia.toml", "[package]\nname = \"demo\"\n");
  write(dir / "main.tul", "fun main() -> i64 { return 5; }\n");
  const auto executables = [&] {
    const fs::directory_iterator files(dir / "cache/objects/run", ec);
    return std::distance(files, fs::directory_iterator{});
  };

  CHECK(run_apart(dir, tulia::codegen::OptLevel::O1) == 5);
  const auto first = executables();
  CHECK(first == 1);
  // The same options again replace the file, also for a changed source.
  write(dir / "main.tul", "fun main() -> i64 { return 6; }\n");
  CHECK(run_apart(dir, tulia::codegen::OptLevel::O1) == 6);
  CHECK(executables() == 1);
  // Others leave it alone, as it may be starting right now.
  CHECK(run_apart(dir, tulia::codegen::OptLevel::O2) == 6);
  CHECK(executables() == 2);

  ::unsetenv("TULIA_CACHE_DIR");
  fs::remove_all(dir, ec);
}

TEST_CASE("A module matching *I on Any recompiles when new types are boxed into Any",
          "[driver][build]") {
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_build_cache_any_fits");
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir / "checker", ec);
  ::setenv("TULIA_CACHE_DIR", (dir / "cache").c_str(), 1);
  write(dir / "tulia.toml", "[package]\nname = \"demo\"\n");
  write(dir / "checker/check.tul", "pub interface Tag {\n"
                                   "    fun tag(self: *Self) -> i64;\n"
                                   "}\n"
                                   "pub fun check_tag(a: Any) -> i64 {\n"
                                   "    return match a {\n"
                                   "        t: *Tag => t.tag(),\n"
                                   "        _ => 0,\n"
                                   "    };\n"
                                   "}\n");
  write(dir / "main.tul",
        "import \"@self/checker\";\n"
        "struct A { v: i64; pub fun tag(self: *Self) -> i64 { return self.v; } }\n"
        "fun main() -> i64 {\n"
        "    return checker.check_tag(A.{ v: 11 } as Any);\n"
        "}\n");

  const Built first = build(dir);
  REQUIRE(first.status == 0);
  CHECK(run(dir) == 11);

  // Replace A with B in main.tul; checker must recompile so its `Any` interface dispatch table
  // includes B.
  write(dir / "main.tul",
        "import \"@self/checker\";\n"
        "struct B { v: i64; pub fun tag(self: *Self) -> i64 { return self.v; } }\n"
        "fun main() -> i64 {\n"
        "    return checker.check_tag(B.{ v: 22 } as Any);\n"
        "}\n");

  const Built second = build(dir);
  REQUIRE(second.status == 0);
  CHECK(second.compiled.contains("@self/checker"));
  CHECK(run(dir) == 22);
  // The program does not tell which of its modules came from the cache.
  const std::string mixed = contents(dir / "program");
  REQUIRE(build(dir).compiled.empty());
  CHECK((contents(dir / "program") == mixed));

  // The same name, but another layout.
  write(dir / "main.tul", "import \"@self/checker\";\n"
                          "struct Part { a: i64; b: i64; }\n"
                          "struct B { p: Part; v: i64;\n"
                          "    pub fun tag(self: *Self) -> i64 { return self.p.b + self.v; } }\n"
                          "fun main() -> i64 {\n"
                          "    const p = Part.{ a: 1, b: 2 };\n"
                          "    return checker.check_tag(B.{ p: p, v: 31 } as Any);\n"
                          "}\n");
  const Built grown = build(dir);
  REQUIRE(grown.status == 0);
  CHECK(grown.compiled.contains("@self/checker"));
  CHECK(run(dir) == 33);
  // Another body alone does not matter.
  write(dir / "main.tul", "import \"@self/checker\";\n"
                          "struct Part { a: i64; b: i64; }\n"
                          "struct B { p: Part; v: i64;\n"
                          "    pub fun tag(self: *Self) -> i64 { return self.p.a + self.v; } }\n"
                          "fun main() -> i64 {\n"
                          "    const p = Part.{ a: 1, b: 2 };\n"
                          "    return checker.check_tag(B.{ p: p, v: 31 } as Any);\n"
                          "}\n");
  const Built body = build(dir);
  CHECK(body.compiled.empty());
  CHECK(run(dir) == 32);

  fs::remove_all(dir, ec);
}

TEST_CASE("What is known of the standard library is kept for each target", "[driver][build]") {
  // `target_has` decides what a function does, and so whether it waits or takes memory.
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_target_summaries");
  std::error_code ec;
  fs::create_directories(dir / "std", ec);
  // At a place of its own, or another test in this process may have looked at it already.
  fs::copy(fs::path(TULIA_SOURCE_STD_DIR) / "core", dir / "std/core", ec);
  REQUIRE_FALSE(ec);
  write(dir / "main.tul", "fun main() { println(\"hi\"); }\n");
  const auto check_for = [&](const std::string& cpu) {
    DriverOptions opts;
    opts.command = Command::Check;
    opts.std_path = (dir / "std").string();
    opts.cache_dir = (dir / "cache").string();
    opts.target_cpu = cpu;
    opts.input_files = {(dir / "main.tul").string()};
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    const int status = Driver(opts).run(in, out, err);
    INFO(err.str());
    REQUIRE(status == 0);
    std::size_t summaries = 0;
    for (const auto& entry : fs::directory_iterator(dir / "cache/objects"))
      summaries += entry.path().filename().string().starts_with("sema_") ? 1 : 0;
    return summaries;
  };
  const std::size_t for_one = check_for(kPlainProcessor);
  CHECK(for_one > 0);
  CHECK(check_for(kPlainProcessor) == for_one);
  CHECK(check_for(kWideProcessor) == 2 * for_one);
  CHECK(check_for(kPlainProcessor) == 2 * for_one);
  (void)tulia::codegen::select_target_cpu("");
  fs::remove_all(dir, ec);
}

TEST_CASE("A damaged summary of a module is replaced", "[driver][check]") {
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_damaged_summary");
  std::error_code ec;
  fs::create_directories(dir / "std", ec);
  fs::copy(fs::path(TULIA_SOURCE_STD_DIR) / "core", dir / "std/core", ec);
  REQUIRE_FALSE(ec);
  write(dir / "main.tul", "fun main() { println(\"hi\"); }\n");
  const auto check = [&] {
    DriverOptions opts;
    opts.command = Command::Check;
    opts.std_path = (dir / "std").string();
    opts.cache_dir = (dir / "cache").string();
    opts.input_files = {(dir / "main.tul").string()};
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    return Driver(opts).run(in, out, err);
  };
  // Another process writes the files, since this one would remember what they say.
  const pid_t child = ::fork();
  REQUIRE(child >= 0);
  if (child == 0)
    ::_exit(check());
  int status = -1;
  REQUIRE(::waitpid(child, &status, 0) == child);
  REQUIRE(status == 0);

  std::map<fs::path, std::string> before;
  for (const auto& entry : fs::directory_iterator(dir / "cache/objects")) {
    if (!entry.path().filename().string().starts_with("sema_"))
      continue;
    const std::string bytes = contents(entry.path());
    before[entry.path()] = bytes;
    write(entry.path(), bytes.substr(0, bytes.size() / 2));
  }
  REQUIRE_FALSE(before.empty());
  CHECK(check() == 0);
  for (const auto& [path, bytes] : before)
    CHECK(contents(path) == bytes);
  fs::remove_all(dir, ec);
}

TEST_CASE("Generic functions may start what only their own module sees", "[driver][build]") {
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_private_started");
  std::error_code ec;
  fs::create_directories(dir / "lib", ec);
  ::setenv("TULIA_CACHE_DIR", (dir / "cache").c_str(), 1);
  write(dir / "tulia.toml", "[package]\nname = \"demo\"\n");
  write(dir / "lib/lib.tul",
        "fun work(n: i64) -> i64 { var s = 0; for i <- 0..n { s += i; } return s; }\n"
        "fun waits(n: i64) -> i64 { yield; return n; }\n"
        "pub fun started![T](x: T, n: i64) -> i64 { _ = x; return wait cor work(n); }\n"
        "pub fun pauses![T](x: T, n: i64) -> i64 { _ = x; return waits(n); }\n");
  write(dir / "main.tul", "import \"@self/lib\";\n"
                          "fun one() -> i64 { return lib.pauses(\"a\", 5); }\n"
                          "fun main() -> i64 { return lib.started(\"a\", 5) + wait cor one(); }\n");
  for (const auto level : {tulia::codegen::OptLevel::O0, tulia::codegen::OptLevel::O2}) {
    CHECK(build(dir, false, Command::Build, level).status == 0);
    CHECK(run(dir) == 15);
  }
  ::unsetenv("TULIA_CACHE_DIR");
  fs::remove_all(dir, ec);
}

TEST_CASE("A build works with a cache that has no room", "[driver][build]") {
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_no_room");
  std::error_code ec;
  fs::create_directories(dir, ec);
  ::setenv("TULIA_CACHE_DIR", (dir / "cache").c_str(), 1);
  ::setenv("TULIA_CACHE_LIMIT", "1", 1);
  write(dir / "main.tul", "fun main() -> i64 { return 7; }\n");
  CHECK(build(dir).status == 0);
  CHECK(run(dir) == 7);
  // Here the objects are loaded into this process after the cache was trimmed.
  CHECK(build(dir, false, Command::Run).status == 7);
  ::unsetenv("TULIA_CACHE_LIMIT");
  ::unsetenv("TULIA_CACHE_DIR");
  // Nothing is left beside the program.
  std::set<std::string> files;
  for (const auto& entry : fs::directory_iterator(dir))
    files.insert(entry.path().filename().string());
  CHECK(files == std::set<std::string>{"cache", "main.tul", "program"});
  fs::remove_all(dir, ec);
}

TEST_CASE("Changing an exported signature from *I to *(I + Send) recompiles dependents",
          "[driver][build]") {
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_build_cache_send_sig");
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir / "api", ec);
  ::setenv("TULIA_CACHE_DIR", (dir / "cache").c_str(), 1);
  write(dir / "tulia.toml", "[package]\nname = \"demo\"\n");
  write(dir / "api/api.tul", "pub interface Job {\n"
                             "    fun val(self: *Self) -> i64;\n"
                             "}\n"
                             "pub fun run_job(j: *Job) -> i64 { return j.val(); }\n");
  write(dir / "main.tul",
        "import \"@self/api\";\n"
        "struct Item { n: i64; pub fun val(self: *Self) -> i64 { return self.n; } }\n"
        "fun main() -> i64 {\n"
        "    const item = Item.{ n: 7 };\n"
        "    return api.run_job(item.& as *api.Job);\n"
        "}\n");

  const Built first = build(dir);
  REQUIRE(first.status == 0);
  CHECK(run(dir) == 7);

  // Change exported signature from `*Job` to `*(Job + Send)`: dependent `main` must recompile
  // (and now fails because `item.& as *api.Job` is not `*(api.Job + Send)`).
  write(dir / "api/api.tul", "pub interface Job {\n"
                             "    fun val(self: *Self) -> i64;\n"
                             "}\n"
                             "pub fun run_job(j: *(Job + Send)) -> i64 { return j.val(); }\n");

  const Built second = build(dir);
  CHECK(second.status != 0);

  // Update `main.tul` to pass `*(api.Job + Send)` and verify clean rebuild.
  write(dir / "main.tul",
        "import \"@self/api\";\n"
        "struct Item { n: i64; pub fun val(self: *Self) -> i64 { return self.n; } }\n"
        "fun main() -> i64 {\n"
        "    const item = Item.{ n: 9 };\n"
        "    return api.run_job(item.& as *(api.Job + Send));\n"
        "}\n");
  const Built third = build(dir);
  REQUIRE(third.status == 0);
  CHECK(run(dir) == 9);

  ::unsetenv("TULIA_CACHE_DIR");
  fs::remove_all(dir, ec);
}

TEST_CASE("Multi-interface *(A + B) and *(B + A) match across modules", "[driver][build]") {
  const fs::path dir = tulia::test_support::unique_temp_dir("tulia_build_cache_multi_iface");
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir / "api", ec);
  ::setenv("TULIA_CACHE_DIR", (dir / "cache").c_str(), 1);
  write(dir / "tulia.toml", "[package]\nname = \"demo\"\n");
  write(dir / "api/api.tul", "pub interface A {\n"
                             "    fun a(self: *Self) -> i64;\n"
                             "}\n"
                             "pub interface B {\n"
                             "    fun b(self: *Self) -> i64;\n"
                             "}\n"
                             "pub fun combine(x: *(A + B)) -> i64 {\n"
                             "    const pa = x as *A;\n"
                             "    const pb = x as *B;\n"
                             "    return pa.a() + pb.b();\n"
                             "}\n");
  write(dir / "main.tul", "import \"@self/api\";\n"
                          "struct Pair {\n"
                          "    x: i64;\n"
                          "    y: i64;\n"
                          "    pub fun a(self: *Self) -> i64 { return self.x; }\n"
                          "    pub fun b(self: *Self) -> i64 { return self.y; }\n"
                          "}\n"
                          "fun main() -> i64 {\n"
                          "    const p = Pair.{ x: 13, y: 29 };\n"
                          "    return api.combine(p.& as *(api.B + api.A));\n"
                          "}\n");

  const Built first = build(dir);
  REQUIRE(first.status == 0);
  CHECK(run(dir) == 42);
  // Second build hits the module cache cleanly.
  CHECK(build(dir).compiled.empty());

  ::unsetenv("TULIA_CACHE_DIR");
  fs::remove_all(dir, ec);
}
