/// @file
/// @brief Tests of programs built from several files: imports, objects, linking, debug information,
///        and the project around the entry file.

#include "../support/temp_dir.hpp"
#include "std_program.hpp"

#include "tulia/codegen/linker.hpp"
#include "tulia/driver/driver.hpp"
#include "tulia/driver/repl.hpp"
#include "tulia/support/logger.hpp"
#include "tulia/support/process.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <ranges>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace tulia::driver;
using namespace tulia::support;

TEST_CASE("Multi-module imports via tulia.toml/tulia.lock and AOT tulia build work E2E",
          "[driver][module][build]") {
  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_aot_multimod_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp / "app/math", ec);
  fs::create_directories(tmp / ".tulia/vendor/extpkg/src", ec);

  {
    std::ofstream f(tmp / "tulia.toml");
    f << "[package]\nname = \"demo\"\nentry = \"app\"\n\n[dependencies]\nextpkg = \"0.1.0\"\n";
  }
  {
    std::ofstream f(tmp / "tulia.lock");
    f << "version = 1\n\n[[package]]\nname = \"extpkg\"\nversion = \"0.1.0\"\nroot = "
         "\".tulia/vendor/extpkg/src\"\ndeps = []\n";
  }
  {
    std::ofstream f(tmp / "app/math/ops.tul");
    f << "pub struct Vec2 { x: i64; y: i64; pub fun new(x: i64, y: i64) -> Self { return Vec2.{ x: "
         "x, y: y }; } }\n"
      << "pub fun add_v(a: Vec2) -> i64 { return a.x + a.y; }\n";
  }
  {
    std::ofstream f(tmp / ".tulia/vendor/extpkg/src/ext.tul");
    f << "pub const BONUS: i64 = 100;\n";
  }
  const fs::path entry_tul = tmp / "main.tul";
  {
    std::ofstream f(entry_tul);
    f << "import \"@self/math\" as m;\n"
      << "import \"extpkg\";\n"
      << "fun main() -> i64 {\n"
      << "    const v = m.Vec2(12, 30);\n"
      << "    return m.add_v(v) + extpkg.BONUS;\n"
      << "}\n";
  }

  // 1. Multi-module JIT run
  {
    DriverOptions opts;
    opts.command = Command::Run;
    opts.input_files = {entry_tul.string()};
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(driver.run(in, out, err) == 142);
    CHECK(err.str() == "");
    CHECK(out.str() == "");
  }

  // 2. Native AOT `tulia build` executable
  const fs::path exe_out = tmp / "demo_bin";
  {
    DriverOptions opts;
    opts.command = Command::Build;
    opts.allow_unused = true; // Not what this test is about.
    opts.output_path = exe_out.string();
    opts.input_files = {entry_tul.string()};
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(driver.run(in, out, err) == 0);
    CHECK(err.str() == "");
    REQUIRE(fs::exists(exe_out));
    const int rc = std::system(exe_out.string().c_str());
    CHECK(WIFEXITED(rc));
    CHECK(WEXITSTATUS(rc) == 142);
  }

  fs::remove_all(tmp, ec);
}

TEST_CASE("An object linked by hand behaves like the program that build makes",
          "[driver][module][build]") {
  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_object_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp / "greeting");
  std::ofstream(tmp / "tulia.toml") << "[package]\nname = \"demo\"\n";
  std::ofstream(tmp / "greeting/greeting.tul")
      << "import \"std/env\";\n"
      << "pub fun check() -> Result![(), str] {\n"
      << "    const name = env.arg(1).unwrap_or(\"nobody\");\n"
      << "    println(f\"hello {name}\");\n"
      << "    if name == \"nobody\" { return Result.Err(\"no name\"); }\n"
      << "    return Result.Ok(());\n"
      << "}\n";
  std::ofstream(tmp / "main.tul")
      << "import \"@self/greeting\";\n"
      << "fun main() -> Result![(), str] { return greeting.check(); }\n";

  const auto build = [&](const fs::path& output, bool emit_obj) {
    DriverOptions opts;
    opts.command = Command::Build;
    opts.allow_unused = true; // Not what this test is about.
    opts.emit = emit_obj ? Emit::Obj : Emit::Exe;
    opts.output_path = output.string();
    opts.input_files = {(tmp / "main.tul").string()};
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(Driver(opts).run(in, out, err) == 0);
    CHECK(err.str() == "");
  };
  build(tmp / "built", false);
  build(tmp / "demo.o", true);
  const fs::path libraries = fs::read_symlink("/proc/self/exe").parent_path() / "../lib";
  const auto linked = tulia::codegen::link_executable(
      {.objects = {tmp / "demo.o"},
       .runtime = {libraries / "runtime/libtulia_rt.a", libraries / "bigint/libtulia_bigint.a"},
       .output = tmp / "linked"});
  INFO((linked ? std::string() : linked.error()));
  REQUIRE(linked.has_value());

  for (const std::vector<std::string>& args :
       {std::vector<std::string>{"you"}, std::vector<std::string>{}}) {
    const auto run = [&](const char* program) {
      std::vector<std::string> command{(tmp / program).string()};
      command.insert(command.end(), args.begin(), args.end());
      return run_process(ProcessRequest{.args = std::move(command)});
    };
    const auto built = run("built");
    const auto by_hand = run("linked");
    REQUIRE(built.has_value());
    REQUIRE(by_hand.has_value());
    CHECK(built->succeeded() == !args.empty());
    CHECK(built->out == (args.empty() ? "hello nobody\n" : "hello you\n"));
    CHECK(by_hand->describe() == built->describe());
    CHECK(by_hand->out == built->out);
    CHECK(by_hand->err == built->err);
  }
  fs::remove_all(tmp, ec);
}

TEST_CASE("An object links only with the runtime for its sanitizer", "[driver][build]") {
  namespace fs = std::filesystem;
  using tulia::codegen::Sanitizer;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_fitting_runtime_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp);
  std::ofstream(tmp / "main.tul") << "fun main() { println(\"hello\"); }\n";
  const fs::path libraries = fs::read_symlink("/proc/self/exe").parent_path() / "../lib";

  struct Kind {
    Sanitizer sanitizer;
    const char* mark;
    std::vector<fs::path> archives;
  };

  const std::vector<Kind> kinds{
      {Sanitizer::None,
       "tulia_rt_built_without_sanitizer",
       {libraries / "runtime/libtulia_rt.a", libraries / "bigint/libtulia_bigint.a"}},
      {Sanitizer::Address, "tulia_rt_built_with_asan", {libraries / "runtime/libtulia_rt_asan.a"}},
      {Sanitizer::Thread, "tulia_rt_built_with_race", {libraries / "runtime/libtulia_rt_tsan.a"}},
  };
  for (const Kind& object : kinds) {
    DriverOptions opts;
    opts.command = Command::Build;
    opts.emit = Emit::Obj;
    opts.sanitizer = object.sanitizer;
    opts.output_path = (tmp / "main.o").string();
    opts.input_files = {(tmp / "main.tul").string()};
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    REQUIRE(Driver(opts).run(in, out, err) == 0);
    for (const Kind& runtime : kinds) {
      INFO(object.mark << " with " << runtime.mark);
      const auto linked = tulia::codegen::link_executable({.objects = {tmp / "main.o"},
                                                           .runtime = runtime.archives,
                                                           .output = tmp / "main",
                                                           .sanitizer = object.sanitizer});
      INFO((linked ? std::string() : linked.error()));
      const bool fits = object.sanitizer == runtime.sanitizer;
      CHECK(linked.has_value() == fits);
      if (!linked)
        CHECK(linked.error().contains(object.mark));
    }
  }
  fs::remove_all(tmp, ec);
}

TEST_CASE("Executables are linked without a shell, so any path works", "[driver][link]") {
  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_link_path_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  const fs::path dir = tmp / "it's \"$(exit 1)\" `x` & co";
  fs::create_directories(dir);
  {
    std::ofstream ofs(dir / "main.tul");
    ofs << "fun main() -> i32 { return 7; }\n";
  }

  const auto build_to = [&](const fs::path& exe_path, std::string& errors) {
    DriverOptions opts;
    opts.command = Command::Build;
    opts.allow_unused = true; // Not what this test is about.
    opts.output_path = exe_path.string();
    opts.input_files = {(dir / "main.tul").string()};
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    const int status = driver.run(in, out, err);
    errors = err.str();
    return status;
  };

  std::string errors;
  CHECK(build_to(dir / "program", errors) == 0);
  CHECK(errors == "");
  REQUIRE(fs::exists(dir / "program"));
  // Run under a plain name: this check is about the linker, not the shell.
  fs::rename(dir / "program", tmp / "program");
  const int rc = std::system((tmp / "program").string().c_str());
  CHECK(WIFEXITED(rc));
  CHECK(WEXITSTATUS(rc) == 7);

  // The output is an existing directory, so the linker itself fails.
  fs::create_directory(dir / "taken");
  CHECK(build_to(dir / "taken", errors) == 1);
  CHECK(errors.contains("error[link]"));

  fs::remove_all(tmp, ec);
}

TEST_CASE("DWARF -g, --frame-pointers, --count, and --instrument-functions work E2E",
          "[driver][codegen][profile][dwarf]") {
  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_phase2_telemetry_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp, ec);

  const fs::path src_tul = tmp / "telemetry.tul";
  {
    std::ofstream f(src_tul);
    f << "@[no_profile]\n"
      << "fun secret(x: i64) -> i64 { return x + 1; }\n\n"
      << "fun work(n: i64) -> i64 {\n"
      << "    region r(cap: 256) {\n"
      << "        const s = f\"v={n}\";\n"
      << "        return secret(s.len() as i64);\n"
      << "    }\n"
      << "}\n\n"
      << "fun main() -> i64 {\n"
      << "    var sum: i64 = 0;\n"
      << "    for var i = 0; i < 3; i += 1 {\n"
      << "        sum += work(i);\n"
      << "    }\n"
      << "    return sum;\n"
      << "}\n";
  }

  // 1. Verify -g and --frame-pointers in emitted IR
  {
    DriverOptions opts;
    opts.command = Command::Build;
    opts.allow_unused = true; // Not what this test is about.
    opts.emit = Emit::Ir;
    opts.emit_debug_info = true;
    opts.frame_pointers = true;
    opts.input_files = {src_tul.string()};
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(driver.run(in, out, err) == 0);
    CHECK(err.str() == "");
    const std::string ir = out.str();
    CHECK(ir.contains("!DICompileUnit"));
    CHECK(ir.contains("!DISubprogram"));
    CHECK(ir.contains("\"frame-pointer\"=\"all\""));
  }

  // 2. Build native AOT binary with -g --frame-pointers --count --instrument-functions
  const fs::path exe_out = tmp / "telemetry_bin";
  const fs::path prof_out = tmp / "prof.json";
  const fs::path trace_out = tmp / "trace.json";
  {
    DriverOptions opts;
    opts.command = Command::Build;
    opts.allow_unused = true; // Not what this test is about.
    opts.emit_debug_info = true;
    opts.frame_pointers = true;
    opts.profile_alloc = true;
    opts.profile_region = true;
    opts.profile_coro = true;
    opts.instrument_functions = true;
    opts.output_path = exe_out.string();
    opts.input_files = {src_tul.string()};
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(driver.run(in, out, err) == 0);
    CHECK(err.str() == "");
    REQUIRE(fs::exists(exe_out));

    const std::string cmd = "TULIA_PROFILE_OUT=\"" + prof_out.string() + "\" TULIA_TRACE_OUT=\"" +
                            trace_out.string() + "\" \"" + exe_out.string() + "\"";
    const int rc = std::system(cmd.c_str());
    CHECK(WIFEXITED(rc));
    // "v=0".."v=2" have len 3, secret(3)=4, 3 * 4 = 12
    CHECK(WEXITSTATUS(rc) == 12);

    REQUIRE(fs::exists(prof_out));
    REQUIRE(fs::exists(trace_out));

    auto read_all = [](const fs::path& p) {
      std::ifstream ifs(p);
      return std::string(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
    };
    const std::string prof_json = read_all(prof_out);
    CHECK(prof_json.contains("\"region_creates\": 3"));
    CHECK(prof_json.contains("\"region_drops\": 3"));
    CHECK(!prof_json.contains("\"alloc_count\": 0"));

    const std::string trace_json = read_all(trace_out);
    CHECK(trace_json.contains("\"name\": \"work\", \"calls\": 3"));
    CHECK(!trace_json.contains("\"secret\""));
  }

  fs::remove_all(tmp, ec);
}

TEST_CASE("Errors in an imported module name its file", "[driver][diag]") {
  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_import_error_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp / "util", ec);
  std::ofstream(tmp / "util/util.tul") << "\n\npub fun broken() -> i64 { return nope; }\n";
  std::ofstream(tmp / "main.tul")
      << "import \"@self/util\";\nfun main() -> i64 { return util.broken(); }\n";

  DriverOptions opts;
  opts.command = Command::Build;
  opts.allow_unused = true; // Not what this test is about.
  opts.emit = Emit::Hir;
  opts.input_files = {(tmp / "main.tul").string()};
  Driver driver(opts);
  std::istringstream in;
  std::ostringstream out;
  std::ostringstream err;
  CHECK(driver.run(in, out, err) != 0);
  CHECK(err.str().contains("util.tul:3:"));
  CHECK(err.str().contains("pub fun broken"));
  CHECK(!err.str().contains("main.tul"));
  fs::remove_all(tmp, ec);
}

TEST_CASE("One error about two equal names shows both places", "[driver][diag]") {
  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_import_clash_test");
  fs::create_directories(tmp / "util");
  fs::create_directories(tmp / "more/util");
  std::ofstream(tmp / "tulia.toml") << "[package]\nname = \"clash\"\n";
  std::ofstream(tmp / "util/util.tul") << "pub fun f() -> i64 { return 1; }\n";
  std::ofstream(tmp / "more/util/util.tul") << "pub fun g() -> i64 { return 2; }\n";
  std::string second_place;
  SECTION("an import and a declaration in another file") {
    std::ofstream(tmp / "main.tul")
        << "import \"@self/util\";\nfun main() { println(util.f()); }\n";
    std::ofstream(tmp / "other.tul") << "\nstruct util { x: i64; }\n";
    second_place = "other.tul:2:8: note: the declaration of 'util'";
  }
  SECTION("two imports") {
    std::ofstream(tmp / "main.tul") << "import \"@self/more/util\";\nimport \"@self/util\";\n"
                                       "fun main() { println(util.g()); }\n";
    second_place = "main.tul:1:1: note: the first import named 'util'";
  }

  DriverOptions opts;
  opts.command = Command::Check;
  opts.error_format = tulia::diag::ErrorFormat::Short;
  opts.input_files = {(tmp / "main.tul").string()};
  Driver driver(opts);
  std::istringstream in;
  std::ostringstream out;
  std::ostringstream err;
  CHECK(driver.run(in, out, err) != 0);
  const std::string text = err.str();
  INFO(text);
  CHECK(text.contains("main.tul"));
  const auto first = text.find("S0001");
  REQUIRE(first != std::string::npos);
  CHECK(text.find("S0001", first + 1) == std::string::npos);
  CHECK(text.contains(second_place));
  std::error_code ec;
  fs::remove_all(tmp, ec);
}

TEST_CASE("An entry file named without a directory finds its modules", "[driver][e2e][modules]") {
  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_bare_entry_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp / "tables", ec);
  // `B` and `C` name constants of their own module.
  std::ofstream(tmp / "tables/tables.tul") << "const A = 2;\npub const B = A + 1;\n"
                                              "pub const C: [B]u8 = [7 as u8; B];\n";
  std::ofstream(tmp / "main.tul") << "import \"@self/tables\";\nfun main() -> i32 {\n"
                                     "    return (tables.B + tables.C[2] as i64 + "
                                     "tables.C.len() as i64) as i32;\n}\n";

  DriverOptions opts;
  opts.command = Command::Run;
  opts.input_files = {"main.tul"};
  Driver driver(opts);
  std::istringstream in;
  std::ostringstream out;
  std::ostringstream err;
  const fs::path before = fs::current_path();
  fs::current_path(tmp);
  const int rc = driver.run(in, out, err);
  fs::current_path(before);
  CHECK(rc == 13);
  CHECK(err.str() == "");
  CHECK(out.str() == "");
  fs::remove_all(tmp, ec);
}

TEST_CASE("build without a file builds the project around it", "[driver][e2e][modules]") {
  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_project_build_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp / "app/util", ec);

  const auto build = [&tmp](const fs::path& from) {
    DriverOptions opts;
    opts.command = Command::Build;
    opts.allow_unused = true; // Not what this test is about.
    opts.output_path = (tmp / "program").string();
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    const fs::path before = fs::current_path();
    fs::current_path(from);
    const int rc = driver.run(in, out, err);
    fs::current_path(before);
    CHECK((rc == 0) == err.str().empty());
    return rc;
  };

  std::ofstream(tmp / "tulia.toml") << "[package]\nname = \"demo\"\nentry = \"app\"\n";
  CHECK(build(tmp) == 1); // no app/main.tul
  std::ofstream(tmp / "app/main.tul")
      << "import \"@self/util\";\nfun main() -> i32 { return util.seven(); }\n";
  std::ofstream(tmp / "app/util/util.tul") << "pub fun seven() -> i32 { return 7; }\n";
  CHECK(build(tmp) == 0);
  CHECK(build(tmp / "app/util") == 0);
  const int rc = std::system((tmp / "program").string().c_str());
  CHECK(WIFEXITED(rc));
  CHECK(WEXITSTATUS(rc) == 7);
  fs::remove_all(tmp, ec);
}

TEST_CASE("Imports that cannot be loaded are reported where they stand",
          "[driver][modules][diag]") {
  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_bad_import_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp / "a", ec);
  fs::create_directories(tmp / "b", ec);

  const auto check = [&tmp] {
    DriverOptions opts;
    opts.command = Command::Check;
    opts.error_format = tulia::diag::ErrorFormat::Short;
    opts.input_files = {(tmp / "main.tul").string()};
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(driver.run(in, out, err) == 1);
    return err.str();
  };

  // Every missing module and every error of syntax, not only the first.
  std::ofstream(tmp / "main.tul") << "import \"@self/a\";\nimport \"@self/gone\";\n";
  std::ofstream(tmp / "a/a.tul") << "\nimport \"@self/lost\";\nfun ) {}\n";
  std::string errors = check();
  CHECK(errors.contains("main.tul:2:1: error[M0001]"));
  CHECK(errors.contains("a.tul:2:1: error[M0001]"));
  CHECK(errors.contains("a.tul:3:5: error[P0001]"));

  std::ofstream(tmp / "main.tul") << "import \"@self/a\";\n";
  std::ofstream(tmp / "a/a.tul") << "import \"@self/b\";\n";
  std::ofstream(tmp / "b/b.tul") << "\nimport \"@self/a\";\n";
  errors = check();
  CHECK(errors.contains("b.tul:2:1: error[M0002]"));
  CHECK(std::ranges::count(errors, '\n') == 1);
  fs::remove_all(tmp, ec);
}

TEST_CASE("@self inside a package means the package, not the program", "[driver][build][modules]") {
  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_package_self_import");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp / "helper", ec);
  fs::create_directories(tmp / "vendor/my-http/helper", ec);

  std::ofstream(tmp / "tulia.toml") << "[package]\nname = \"demo\"\n"
                                       "[dependencies]\n\"@acme/my-http\" = \"1.0.0\"\n";
  std::ofstream(tmp / "tulia.lock")
      << "version = 1\n[[package]]\nname = \"@acme/my-http\"\nversion = \"1.0.0\"\n"
         "root = \"vendor/my-http\"\ndeps = []\n";
  // Both have a module `helper`, and both are part of the program.
  std::ofstream(tmp / "helper/helper.tul") << "pub fun number() -> i64 { return 40; }\n";
  std::ofstream(tmp / "vendor/my-http/helper/helper.tul")
      << "pub fun number() -> i64 { return 2; }\n";
  std::ofstream(tmp / "vendor/my-http/http.tul")
      << "import \"@self/helper\";\npub fun number() -> i64 { return helper.number(); }\n";
  std::ofstream(tmp / "main.tul")
      << "import \"@self/helper\";\nimport \"@acme/my-http\" as http;\n"
         "fun main() -> i32 { return (helper.number() + http.number()) as i32; }\n";

  DriverOptions opts;
  opts.command = Command::Run;
  opts.input_files = {(tmp / "main.tul").string()};
  Driver driver(opts);
  std::istringstream in;
  std::ostringstream out;
  std::ostringstream err;
  CHECK(driver.run(in, out, err) == 42);
  CHECK(err.str().empty());
  fs::remove_all(tmp, ec);
}

TEST_CASE("Standalone file without tulia.toml imports @self/helper beside it",
          "[driver][build][modules]") {
  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_standalone_self_import");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp / "helper", ec);

  std::ofstream(tmp / "helper/helper.tul")
      << "pub fun double_it(x: i64) -> i64 { return x * 2; }\n";
  // Without a `tulia.toml`, a folder `src` is like any other.
  fs::create_directories(tmp / "src/helper", ec);
  std::ofstream(tmp / "src/helper/helper.tul")
      << "pub fun double_it(x: i64) -> i64 { return x; }\n";
  std::ofstream(tmp / "main.tul") << "import \"@self/helper\";\n"
                                  << "fun main() -> i32 { return helper.double_it(21) as i32; }\n";

  DriverOptions opts;
  opts.command = Command::Run;
  opts.input_files = {(tmp / "main.tul").string()};
  Driver driver(opts);
  std::istringstream in;
  std::ostringstream out;
  std::ostringstream err;
  CHECK(driver.run(in, out, err) == 42);
  CHECK(err.str().empty());
  fs::remove_all(tmp, ec);
}
