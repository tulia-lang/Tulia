/// @file
/// @brief Which files make up a program, and how the commands find it.

#include "../support/temp_dir.hpp"
#include "program_files.hpp"

#include "tulia/driver/driver.hpp"
#include "tulia/module/module_graph.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;
using namespace tulia::driver;

namespace {

/// @brief A folder with source files, removed at the end.
class Folder {
public:
  /// @brief Makes an empty folder.
  /// @param name What its name starts with.
  explicit Folder(const std::string& name) : path_(tulia::test_support::unique_temp_dir(name)) {
    std::error_code ec;
    fs::remove_all(path_, ec);
    fs::create_directories(path_);
  }

  ~Folder() {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }

  Folder(const Folder&) = delete;
  Folder& operator=(const Folder&) = delete;

  /// @brief Writes a file.
  /// @param name Its path in the folder.
  /// @param text Its content.
  void write(const std::string& name, const std::string& text) const {
    fs::create_directories((path_ / name).parent_path());
    std::ofstream(path_ / name) << text;
  }

  /// @brief Names something in the folder.
  /// @param name Its path in the folder.
  /// @return The whole path.
  [[nodiscard]] std::string at(const std::string& name) const {
    return (path_ / name).string();
  }

  /// @brief Returns the folder.
  [[nodiscard]] const fs::path& path() const {
    return path_;
  }

private:
  fs::path path_;
};

/// @brief What a command left behind.
struct Outcome {
  int status = 0;  ///< Exit status.
  std::string err; ///< Standard error.
};

/// @brief Runs a command in a folder.
/// @param command Command to run.
/// @param where Current directory meanwhile.
/// @param files Its arguments.
/// @param alone Whether `--alone` is given.
/// @return Its status and errors.
Outcome run_in(Command command, const fs::path& where, std::vector<std::string> files,
               bool alone = false) {
  DriverOptions opts;
  opts.command = command;
  opts.input_files = std::move(files);
  opts.alone = alone;
  Driver driver(opts);
  std::istringstream in;
  std::ostringstream out;
  std::ostringstream err;
  const fs::path before = fs::current_path();
  fs::current_path(where);
  const int status = driver.run(in, out, err);
  fs::current_path(before);
  return {.status = status, .err = err.str()};
}

} // namespace

TEST_CASE("A program is a file with a function main outside of any type", "[driver][program]") {
  CHECK(declares_main("fun main() {}"));
  CHECK(declares_main(
      "import \"std/io\";\nstruct S { x: i64; }\n@[inline]\npub fun main() -> i32 {"));
  CHECK_FALSE(declares_main(""));
  CHECK_FALSE(declares_main("// fun main() {}\nconst S = \"fun main() {}\";"));
  CHECK_FALSE(declares_main("fun main_loop() {}"));
  CHECK_FALSE(declares_main("struct S { fun main(self: Self) {} }"));
  CHECK_FALSE(declares_main("fun f() { main(); }"));
}

TEST_CASE("Files without a main belong to every program of the folder", "[driver][program]") {
  const Folder folder("tulia_program_files");
  folder.write("a.tul", "fun main() { shared(); }");
  folder.write("b.tul", "fun main() { only_for_b(); }");
  folder.write("shared.tul", "fun shared() {}");
  folder.write("shared_test.tul", "@[test] fun t() { only_for_tests(); }");
  folder.write("notes.txt", "fun main() {}");
  folder.write("deeper/c.tul", "fun main() {}");

  const ProgramFiles beside = files_beside(folder.at("a.tul"));
  CHECK(beside.shared == std::vector<fs::path>{folder.at("shared.tul")});
  CHECK(beside.names_elsewhere ==
        std::vector<std::string>{"main", "only_for_b", "only_for_tests", "t", "test"});
  CHECK(programs_in(folder.path()).value() ==
        std::vector<fs::path>{folder.at("a.tul"), folder.at("b.tul")});
  CHECK(only_program_in(folder.path()).error().contains("'a.tul', 'b.tul'"));
  CHECK(only_program_in(folder.at("deeper")).value() == folder.at("deeper/c.tul"));
}

TEST_CASE("run takes a file, a folder, or the entry of the project", "[driver][program]") {
  const Folder folder("tulia_program_run");
  folder.write("tulia.toml", "[package]\nname = \"demo\"\n");
  folder.write("one/start.tul", "fun main() -> i32 { return number(); }");
  folder.write("one/number.tul", "fun number() -> i32 { return 3; }");
  folder.write("two/a.tul", "fun main() -> i32 { return 4; }");
  folder.write("two/b.tul", "fun main() -> i32 { return 5; }");

  CHECK(run_in(Command::Run, folder.path(), {"one/start.tul"}).status == 3);
  CHECK(run_in(Command::Run, folder.path() / "one", {"start.tul"}).status == 3);
  CHECK(run_in(Command::Run, folder.path(), {"one"}).status == 3);
  CHECK(run_in(Command::Run, folder.path(), {"two/b.tul"}).status == 5);
  CHECK(run_in(Command::Run, folder.path(), {"two"}).err.contains("2 programs"));
  // Neither the folder of tulia.toml nor `src` has a program.
  CHECK(run_in(Command::Run, folder.path(), {}).status == 1);

  SECTION("entry names a file") {
    folder.write("tulia.toml", "[package]\nname = \"demo\"\nentry = \"two/a.tul\"\n");
    CHECK(run_in(Command::Run, folder.path(), {}).status == 4);
    CHECK(run_in(Command::Run, folder.path() / "one", {}).status == 4);
  }

  SECTION("entry names a folder") {
    folder.write("tulia.toml", "[package]\nname = \"demo\"\nentry = \"one\"\n");
    CHECK(run_in(Command::Run, folder.path(), {}).status == 3);
  }

  SECTION("without entry, the folder of tulia.toml is used, or src") {
    folder.write("main.tul", "fun main() -> i32 { return 6; }");
    CHECK(run_in(Command::Run, folder.path(), {}).status == 6);
    folder.write("src/app.tul", "fun main() -> i32 { return 7; }");
    CHECK(run_in(Command::Run, folder.path(), {}).status == 7);
  }

  SECTION("--alone leaves out the rest of the folder") {
    CHECK(run_in(Command::Run, folder.path(), {"one/start.tul"}, true).status == 1);
    CHECK(run_in(Command::Run, folder.path(), {"two/a.tul"}, true).status == 4);
  }
}

TEST_CASE("check covers every program of a folder, or the folder as a module",
          "[driver][program]") {
  const Folder folder("tulia_program_check");
  folder.write("app/a.tul", "fun main() { println(shared()); }");
  folder.write("app/b.tul", "fun main() { println(missing()); println(shared()); }");
  folder.write("app/shared.tul", "fun shared() -> i64 { return 1; }");
  folder.write("lib/half.tul", "pub fun half() -> i64 { return other(); }");
  folder.write("lib/other.tul", "fun other() -> i64 { return 1; }");

  const Outcome all = run_in(Command::Check, folder.path(), {"app"});
  CHECK(all.status == 1);
  CHECK(all.err.contains("missing"));
  CHECK(run_in(Command::Check, folder.path(), {"app/a.tul"}).status == 0);
  CHECK(run_in(Command::Check, folder.path(), {"lib"}).status == 0);
  CHECK(run_in(Command::Check, folder.path(), {"lib/half.tul", "lib/other.tul"}).status == 0);

  // An error in a shared file is reported once for a module, and names its file.
  folder.write("lib/other.tul", "fun other() -> i64 { return \"text\"; }");
  const Outcome wrong = run_in(Command::Check, folder.path(), {"lib/half.tul", "lib/other.tul"});
  CHECK(wrong.status == 1);
  const auto first = wrong.err.find("other.tul:1");
  REQUIRE(first != std::string::npos);
  CHECK(wrong.err.find("error[", wrong.err.find("error[") + 1) == std::string::npos);
}

TEST_CASE("A name that another program of the folder uses is not unused", "[driver][program]") {
  const Folder folder("tulia_program_unused");
  folder.write("a.tul", "fun main() {}");
  folder.write("b.tul", "fun main() { for_b(); }");
  folder.write("shared.tul", "fun for_b() {}\n");
  CHECK(run_in(Command::Check, folder.path(), {"a.tul"}).err.empty());

  folder.write("shared.tul", "fun for_b() {}\nfun for_nobody() {}\n");
  const Outcome unused = run_in(Command::Check, folder.path(), {"a.tul"});
  CHECK(unused.err.contains("'for_nobody'"));
  CHECK_FALSE(unused.err.contains("'for_b'"));
}

TEST_CASE("An entry that names a file still finds the modules beside it", "[driver][program]") {
  const Folder folder("tulia_program_entry");
  folder.write("tulia.toml", "[package]\nname = \"demo\"\nentry = \"app/start.tul\"\n");
  folder.write("app/start.tul",
               "import \"@self/util\";\nfun main() -> i32 { return util.seven(); }\n");
  folder.write("app/util/util.tul", "pub fun seven() -> i32 { return 7; }\n");
  CHECK(run_in(Command::Run, folder.path(), {}).status == 7);

  tulia::module::ModuleSearchConfig cfg;
  cfg.project_root = folder.path();
  cfg.manifest.entry = "app/start.tul";
  CHECK(tulia::module::entry_of(cfg) == folder.path() / "app/start.tul");
  CHECK(tulia::module::resolve_import_directory("@self/util", cfg).value() ==
        folder.path() / "app/util");
}

TEST_CASE("A program that imports itself is told that it need not", "[driver][modules][diag]") {
  const Folder folder("tulia_import_itself");
  folder.write("tulia.toml", "[package]\nname = \"demo\"\n");
  folder.write("main.tul", "import \"@self\" as app;\nfun main() { app.f(); }\n");
  folder.write("other.tul", "pub fun f() {}\n");
  const Outcome outcome = run_in(Command::Check, folder.path(), {"main.tul"});
  CHECK(outcome.status == 1);
  CHECK(outcome.err.contains("M0002"));
  CHECK_FALSE(outcome.err.contains("third module"));
}

TEST_CASE("A module has one name, also in a whole program", "[driver][modules][diag]") {
  const Folder folder("tulia_second_name");
  folder.write("tulia.toml",
               "[package]\nname = \"demo\"\n[paths]\nroots = [\"src/libs\", \"tools\"]\n");
  folder.write("src/libs/util/util.tul", "pub struct P { pub x: i32; }\n");
  folder.write("src/area/area.tul",
               "import \"@self/util\";\npub fun take(p: util.P) -> i32 { return p.x; }\n");
  folder.write("tools/seven/seven.tul", "pub const SEVEN: i32 = 7;\n");
  const auto run_with = [&folder](const std::string& util) {
    folder.write("src/main.tul", "import \"@self/area\";\nimport \"@self/seven\";\nimport \"" +
                                     util +
                                     "\";\nfun main() -> i32 { return area.take(util.P.{ x: "
                                     "seven.SEVEN }); }\n");
    return run_in(Command::Run, folder.path(), {});
  };
  CHECK(run_with("@self/util").status == 7);
  const Outcome second = run_with("@self/libs/util");
  CHECK(second.status == 1);
  CHECK(second.err.contains("M0001"));
  CHECK(second.err.contains("write '@self/util'"));
}
