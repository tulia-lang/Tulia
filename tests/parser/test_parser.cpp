#include "../support/temp_dir.hpp"

#include "tulia/ast/ast_printer.hpp"
#include "tulia/ast/declarations.hpp"
#include "tulia/ast/expressions.hpp"
#include "tulia/diag/codes.hpp"
#include "tulia/diag/diagnostic.hpp"
#include "tulia/module/lockfile.hpp"
#include "tulia/module/manifest.hpp"
#include "tulia/module/module_graph.hpp"
#include "tulia/parser/parser.hpp"
#include "tulia/source/source_buffer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

using namespace tulia::ast;
using namespace tulia::diag;
using namespace tulia::module;
using namespace tulia::parser;
using namespace tulia::source;

namespace {

ParseResult parse_src(std::string src, DiagnosticEngine& diag) {
  SourceBuffer buf("unit.tul", std::move(src));
  Parser p(buf, diag);
  return p.parse_program();
}

} // namespace

TEST_CASE("Parser enforces exact 10-level Pratt precedence and right-associative **",
          "[parser][expr]") {
  DiagnosticEngine diag;
  SourceBuffer buf("expr.tul", "1 + 2 * 3 ** 2 ** 3 as i64 - -4");
  Parser p(buf, diag);
  BumpArena arena;
  const Expr* expr = p.parse_single_expr(arena);

  CHECK_FALSE(diag.has_errors());
  // `**` is right-associative; `as` binds tighter than `**`; unary `-` binds tighter than `as`.
  const std::string dump = format_expr(expr);
  CHECK(dump == "(bin - (bin + (int 1) (bin * (int 2) (bin ** (int 3) (bin ** (int 2) (cast (int "
                "3) as i64))))) (unary - (int 4)))");
}

TEST_CASE(
    "Parser handles full top-level items, structs, enums, interfaces, generics, and doc comments",
    "[parser]") {
  const std::string src = R"(
import "std/io" as io;

/// 2D vector
pub packed struct Vec2![T: Numeric] {
    pub x: T;
    pub y: T;

    fun norm_sq(self: *Self) -> T {
        return self.x * self.x + self.y * self.y;
    }
}

enum Option![T] {
    Some(T),
    None,
}

interface Drop {
    fun drop(self: *mut Self);
}

type Idx = usize;
const MAX_N: usize = 64;
)";

  DiagnosticEngine diag;
  auto parsed = parse_src(src, diag);
  CHECK_FALSE(diag.has_errors());
  REQUIRE(parsed.program.imports.size() == 1);
  CHECK(parsed.program.imports[0].path == "std/io");
  CHECK(parsed.program.imports[0].alias == "io");
  REQUIRE(parsed.program.items.size() == 5);

  const auto* st = std::get_if<StructDecl>(&parsed.program.items[0]->kind);
  REQUIRE(st != nullptr);
  CHECK(st->is_pub);
  CHECK(st->is_packed);
  CHECK(st->name == "Vec2");
  CHECK(st->doc_comment == " 2D vector");
  REQUIRE(st->generics.size() == 1);
  CHECK(st->generics[0].name == "T");
  REQUIRE(st->fields.size() == 2);
  REQUIRE(st->methods.size() == 1);

  const std::string ast_dump = format_ast(parsed.program);
  CHECK(ast_dump.contains("packed struct Vec2![T: Numeric]"));
  CHECK(ast_dump.contains("enum Option![T]"));
  CHECK(ast_dump.contains("interface Drop"));
}

TEST_CASE("Parser parses for <- loops, 3-clause loops, labels, then/finally, f-strings, regions, "
          "cor, and closures",
          "[parser][control]") {
  const std::string src = R"(
fun demo(items: []i64, ch: Chan![i64]) -> str {
    var acc = 0;
    :outer for idx, item <- items {
        if item < 0 { continue :outer; }
        acc += item;
    } then {
        acc += 1;
    } finally {
        ch <- acc;
    }

    for var i = 0; i < 10; i += 1 {
        acc += i;
    }

    const r = region work(cap: 4096) {
        const p = Point.{ x: 1, y: 2 };
        const t = cor compute@(region: work)(p.&);
        yield wait t;
    };

    const f = fun[acc, move ch](a: i64) -> i64 { return a + acc; };
    return f"acc={acc:x}, r={r:>4}, ch={'a'}";
}
)";

  DiagnosticEngine diag;
  auto parsed = parse_src(src, diag);
  CHECK_FALSE(diag.has_errors());
  REQUIRE(parsed.program.items.size() == 1);

  const std::string dump = format_ast(parsed.program);
  CHECK(dump.contains("(range idx, item <- (id items))"));
  CHECK(dump.contains("(then "));
  CHECK(dump.contains("(finally "));
  CHECK(dump.contains("(chan-send (id ch) (id acc))"));
  CHECK(dump.contains("(region work (cap (int 4096))"));
  CHECK(dump.contains("(closure [(id acc) (unary move (id ch))]"));
  CHECK(dump.contains("(fstr "));
  CHECK(dump.contains(":x)"));
  CHECK(dump.contains(":>4)"));
}

TEST_CASE("Parser recovers cleanly across multiple syntax errors", "[parser][diag]") {
  const std::string src = R"(
fun broken() -> i64 {
    const a = 1 + ;
    var b = 42;
    const s = f"bad={b:9q}";
    return b;
}
)";
  DiagnosticEngine diag;
  auto parsed = parse_src(src, diag);
  CHECK(diag.has_errors());
  CHECK(diag.error_count() >= 2);
  REQUIRE(parsed.program.items.size() == 1);
}

TEST_CASE("Module manifest parser and acyclic import DAG detector work accurately", "[module]") {
  const std::string toml = R"(
# Project manifest
[package]
name = "demo_app"
tulia = "0.1"
entry = "src"

[paths]
roots = ["src", "vendor"]

[dependencies]
math = "0.1.0"
)";
  auto m = parse_manifest(toml);
  REQUIRE(m.has_value());
  CHECK(m->package_name == "demo_app");
  REQUIRE(m->tulia_version.has_value());
  CHECK(m->tulia_version->to_string() == "0.1");
  REQUIRE(m->search_paths.size() == 2);
  CHECK(m->deps["math"] == "0.1.0");

  // Acyclic DAG: app -> math -> core
  std::map<std::string, ModuleNode> dag;
  dag["core"] = ModuleNode{.name = "core"};
  dag["math"] = ModuleNode{.name = "math", .imports = {"core"}};
  dag["app"] = ModuleNode{.name = "app", .imports = {"math", "core"}};
  auto order = resolve_module_order(dag);
  REQUIRE(order.has_value());
  REQUIRE(order->size() == 3);
  CHECK((*order)[0] == "core");
  CHECK((*order)[1] == "math");
  CHECK((*order)[2] == "app");

  // Cycle: a -> b -> a
  std::map<std::string, ModuleNode> cyclic;
  cyclic["a"] = ModuleNode{.name = "a", .imports = {"b"}};
  cyclic["b"] = ModuleNode{.name = "b", .imports = {"a"}};
  auto bad = resolve_module_order(cyclic);
  REQUIRE_FALSE(bad.has_value());
  CHECK(bad.error().from == "b");
  CHECK(bad.error().to == "a");
}

TEST_CASE("Lockfile parser and deterministic import directory resolver work accurately",
          "[module][lockfile]") {
  const std::string lock_toml = R"(
version = 1

[[package]]
name = "acme_crypto"
version = "0.4.1"
root = ".tulia/vendor/acme_crypto-0.4.1/src"
deps = []

[[package]]
name = "json_extra"
version = "1.2.0"
root = ".tulia/vendor/json_extra-1.2.0/src"
deps = ["acme_crypto"]
)";
  auto lf = parse_lockfile(lock_toml);
  REQUIRE(lf.has_value());
  CHECK(lf->version == 1);
  REQUIRE(lf->packages.size() == 2);
  CHECK(lf->packages[0].name == "acme_crypto");
  CHECK(lf->packages[0].version == "0.4.1");
  CHECK(lf->packages[0].root == ".tulia/vendor/acme_crypto-0.4.1/src");
  CHECK(lf->packages[1].deps == std::vector<std::string>{"acme_crypto"});

  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_mod_resolve_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp / "std/io", ec);
  fs::create_directories(tmp / "proj/app/math", ec);
  fs::create_directories(tmp / "proj/.tulia/vendor/acme_crypto-0.4.1/src", ec);

  auto touch = [](const fs::path& p) {
    std::ofstream f(p);
    f << "pub fun noop() -> i64 { return 0; }\n";
  };
  touch(tmp / "std/io/io.tul");
  touch(tmp / "proj/app/math/ops.tul");
  touch(tmp / "proj/.tulia/vendor/acme_crypto-0.4.1/src/crypto.tul");

  ModuleSearchConfig cfg;
  cfg.std_root = tmp / "std";
  cfg.project_root = tmp / "proj";
  cfg.manifest.deps["acme_crypto"] = "0.4.1";
  cfg.lockfile = *lf;

  auto r_std = resolve_import_directory("std/io", cfg);
  REQUIRE(r_std.has_value());
  CHECK(fs::equivalent(*r_std, tmp / "std/io"));

  auto r_loc = resolve_import_directory("@self/app/math", cfg);
  REQUIRE(r_loc.has_value());
  CHECK(fs::equivalent(*r_loc, tmp / "proj/app/math"));

  // Bare local module path must not resolve as local without `@self/`.
  CHECK_FALSE(resolve_import_directory("app/math", cfg).has_value());

  auto r_pkg = resolve_import_directory("acme_crypto", cfg);
  REQUIRE(r_pkg.has_value());
  CHECK(fs::equivalent(*r_pkg, tmp / "proj/.tulia/vendor/acme_crypto-0.4.1/src"));

  // `@self` never falls through to external packages.
  CHECK_FALSE(resolve_import_directory("@self/acme_crypto", cfg).has_value());

  // Reserved prefixes are rejected.
  CHECK_FALSE(resolve_import_directory("self/app/math", cfg).has_value());
  CHECK_FALSE(resolve_import_directory("@std/io", cfg).has_value());
  CHECK_FALSE(resolve_import_directory("@core", cfg).has_value());

  // Scoped package `@acme/my-http` in lockfile.
  fs::create_directories(tmp / "proj/.tulia/vendor/my-http/client", ec);
  touch(tmp / "proj/.tulia/vendor/my-http/http.tul");
  touch(tmp / "proj/.tulia/vendor/my-http/client/client.tul");
  cfg.manifest.deps["@acme/my-http"] = "1.0.0";
  cfg.lockfile.packages.push_back(LockPackage{
      .name = "@acme/my-http",
      .version = "1.0.0",
      .root = ".tulia/vendor/my-http",
      .deps = {},
  });
  auto r_scoped_root = resolve_import_directory("@acme/my-http", cfg);
  REQUIRE(r_scoped_root.has_value());
  CHECK(fs::equivalent(*r_scoped_root, tmp / "proj/.tulia/vendor/my-http"));
  auto r_scoped_sub = resolve_import_directory("@acme/my-http/client", cfg);
  REQUIRE(r_scoped_sub.has_value());
  CHECK(fs::equivalent(*r_scoped_sub, tmp / "proj/.tulia/vendor/my-http/client"));

  // `@self` resolves to the package root when it contains `.tul` files.
  touch(tmp / "proj/root.tul");
  auto r_self_root = resolve_import_directory("@self", cfg);
  REQUIRE(r_self_root.has_value());
  CHECK(fs::equivalent(*r_self_root, tmp / "proj"));

  fs::remove_all(tmp, ec);
}

TEST_CASE("Parser validates Go-style string imports and rejects malformed paths", "[parser]") {
  // Valid imports: std, @self, @self root with alias, hyphenated & scoped packages with alias.
  {
    DiagnosticEngine diag;
    auto parsed = parse_src(R"(
import "std/io";
import "std/io" as my_io;
import "@self/math/vec";
import "@self" as app;
import "acme-crypto/hash";
import "@acme/my-http" as http;
fun main() {}
)",
                            diag);
    CHECK_FALSE(diag.has_errors());
    REQUIRE(parsed.program.imports.size() == 6);
    CHECK(parsed.program.imports[0].path == "std/io");
    CHECK(parsed.program.imports[0].alias.empty());
    CHECK(parsed.program.imports[1].alias == "my_io");
    CHECK(parsed.program.imports[3].path == "@self");
    CHECK(parsed.program.imports[3].alias == "app");
    CHECK(parsed.program.imports[5].path == "@acme/my-http");
    CHECK(parsed.program.imports[5].alias == "http");
  }

  // Each path of the first list has a name, so that nothing but the path is wrong.
  const std::vector<std::string> bad_imports = {
      R"(import std.io;)",
      R"(import app.math as m;)",
      R"(import "" as x;)",
      R"(import "std/io/" as x;)",
      R"(import "/std/io" as x;)",
      R"(import "std//io" as x;)",
      R"(import "@self/../secret" as x;)",
      R"(import "@self/./math" as x;)",
      R"(import "std/ io" as x;)",
      R"(import "std/io\0" as x;)",
      R"(import "@self/a!b" as x;)",
      R"(import r"std/io" as x;)",
      R"(import "@std/io" as x;)",
      R"(import "@core" as x;)",
      R"(import "self/math" as x;)",
      R"(import "std.io" as x;)",
      R"(import "@self/my.mod" as x;)",
      R"(import "acme.lib" as x;)",
      R"(import "@acme" as x;)",
      R"(import "@/http" as x;)",
      R"(import ( "std/io" );)",
      // These have none, and need one.
      R"(import "@acme/my-http";)",
      R"(import "@self";)",
      R"(import "pkg/2d";)",
      R"(import "pkg/match";)",
  };
  for (const std::string& line : bad_imports) {
    DiagnosticEngine diag;
    (void)parse_src(line + "\nfun main() {}\n", diag);
    INFO("input: " << line);
    CHECK(diag.has_errors());
    REQUIRE_FALSE(diag.diagnostics().empty());
    CHECK(diag.diagnostics().front().code == Code::P0001);
  }
}

TEST_CASE("The hint for an old import keeps its name", "[parser][diag]") {
  const auto hint_for = [](const std::string& line) {
    DiagnosticEngine diag;
    (void)parse_src(line + "\nfun main() {}\n", diag);
    REQUIRE(diag.diagnostics().size() == 1);
    return diag.diagnostics().front().hint;
  };
  CHECK(hint_for("import std.io;").contains("import \"std/io\";"));
  CHECK(hint_for("import std.io as x;").contains("import \"std/io\" as x;"));
  CHECK(hint_for("import app.math as m;").contains("import \"@self/app/math\" as m;"));
}

TEST_CASE("Each directory of a project is imported by one name", "[module]") {
  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_one_name_test");
  const auto touch = [&tmp](const fs::path& file) {
    fs::create_directories((tmp / file).parent_path());
    std::ofstream(tmp / file) << "pub fun noop() {}\n";
  };
  for (const char* file :
       {"src/app.tul", "src/util/util.tul", "src/libs/inner/inner.tul", "src/inner/inner.tul",
        "src/libs/deep/deep.tul", "tools/tools.tul", "extra/more/more.tul",
        "src/vendor/acme/hash/hash.tul", "src/vendor/acme/acme.tul"})
    touch(file);
  ModuleSearchConfig cfg;
  cfg.project_root = tmp;
  cfg.manifest.package_name = "demo";
  cfg.lockfile.packages.push_back(
      LockPackage{.name = "acme", .version = "1", .root = "src/vendor/acme", .deps = {}});
  // The error is the right name, if there is one.
  const auto finds = [&cfg](std::string_view path) {
    return resolve_import_directory(path, cfg).has_value();
  };
  const auto hints = [&cfg](std::string_view path, const std::string& name) {
    const auto dir = resolve_import_directory(path, cfg);
    return !dir && dir.error().contains("write '" + name + "'");
  };

  // Only the root of the package is searched, not the directory of `tulia.toml` around it.
  CHECK(finds("@self"));
  CHECK(finds("@self/util"));
  CHECK_FALSE(finds("@self/src/util"));
  CHECK_FALSE(finds("@self/src"));
  CHECK_FALSE(finds("@self/tools"));
  CHECK_FALSE(finds("@self/more"));
  // A package inside the project is no part of it.
  CHECK(finds("acme/hash"));
  CHECK(hints("@self/vendor/acme/hash", "acme/hash"));
  CHECK(hints("@self/vendor/acme", "acme"));

  // `[paths] roots` adds places. Where they overlap, the shortest name is the right one.
  cfg.manifest.search_paths = {"extra", "src/libs", "."};
  CHECK(finds("@self/more"));
  CHECK(finds("@self/tools"));
  CHECK(finds("@self/deep"));
  CHECK(hints("@self/libs/deep", "@self/deep"));
  CHECK(hints("@self/src/util", "@self/util"));
  CHECK(hints("@self/src", "@self"));
  // `@self/inner` is the one of the first root, so the other keeps its longer name.
  CHECK(fs::equivalent(resolve_import_directory("@self/inner", cfg).value(), tmp / "src/inner"));
  CHECK(finds("@self/libs/inner"));
  CHECK(module_name_of(tmp / "src/libs/inner", cfg) == "@self/libs/inner");
  CHECK(module_name_of(tmp / "src/libs/deep", cfg) == "@self/deep");
  CHECK(module_name_of(tmp / "src/vendor/acme/hash", cfg) == "acme/hash");
  CHECK(module_name_of(tmp / "src", cfg) == "@self");

  // `@self` is the root of the package, never another root.
  std::error_code ec;
  fs::remove(tmp / "src/app.tul", ec);
  touch("extra/extra.tul");
  CHECK_FALSE(finds("@self"));
  fs::remove_all(tmp, ec);
}

TEST_CASE("Tulia version parsing, manifest keys, and dependency version checks",
          "[module][version]") {
  const auto v01 = parse_tulia_version("0.1");
  REQUIRE(v01.has_value());
  CHECK(v01->to_string() == "0.1");
  const auto v012 = parse_tulia_version("0.1.2");
  REQUIRE(v012.has_value());
  CHECK(v012->to_string() == "0.1.2");
  const auto v09 = parse_tulia_version("0.9");
  const auto v010 = parse_tulia_version("0.10");
  const auto v10 = parse_tulia_version("1.0");
  REQUIRE(v09.has_value());
  REQUIRE(v010.has_value());
  REQUIRE(v10.has_value());
  CHECK(*v010 > *v09);
  CHECK(*v012 > *v01);
  CHECK(*v10 > *v010);
  CHECK(is_compiler_older(*v01, *v012));
  CHECK_FALSE(is_compiler_older(*v012, *v01));
  CHECK(is_newer_breaking_release(*v010, *v09));
  CHECK_FALSE(is_newer_breaking_release(*v012, *v01));
  CHECK_FALSE(is_newer_breaking_release(*parse_tulia_version("1.2"), *v10));

  for (const std::string_view bad :
       {"", "0", "one", "0.1.2.3", "01.2", "0.1a", ".1", "0.1.", "0..1"}) {
    INFO(bad);
    CHECK_FALSE(parse_tulia_version(bad).has_value());
  }

  // `edition` is refused with a hint to use `tulia`.
  const auto ed = parse_manifest("[package]\nname = \"p\"\nedition = \"2026\"\n");
  REQUIRE_FALSE(ed.has_value());
  CHECK(ed.error().contains("tulia.toml:3:"));
  CHECK(ed.error().contains("edition"));
  CHECK(ed.error().contains("tulia"));

  // Unknown keys under `[package]` are refused with line number and suggestion.
  const auto unk = parse_manifest("[package]\nname = \"p\"\ntulai = \"0.1\"\n");
  REQUIRE_FALSE(unk.has_value());
  CHECK(unk.error().contains("tulia.toml:3:"));
  CHECK(unk.error().contains("did you mean 'tulia'"));

  // Malformed `tulia` version reports line number.
  const auto mal = parse_manifest("[package]\nname = \"p\"\ntulia = \"one\"\n");
  REQUIRE_FALSE(mal.has_value());
  CHECK(mal.error().contains("tulia.toml:3:"));

  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_version_check_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp / "deps/newdep/src", ec);
  fs::create_directories(tmp / "deps/olddep", ec);
  {
    std::ofstream(tmp / "deps/newdep/tulia.toml") << "[package]\nname = \"newdep\"\n"
                                                  << "tulia = \"0.2\"\n";
    std::ofstream(tmp / "deps/olddep/tulia.toml") << "[package]\nname = \"olddep\"\n"
                                                  << "tulia = \"0.1\"\n";
  }

  ModuleSearchConfig cfg;
  cfg.project_root = tmp;
  cfg.manifest = *parse_manifest("[package]\nname = \"app\"\ntulia = \"0.1\"\n");

  // Equal compiler version succeeds with no older-manifest notice.
  const auto eq = check_manifest_versions(cfg, *parse_tulia_version("0.1.0"));
  REQUIRE(eq.has_value());
  CHECK(eq->empty());

  // Older compiler refuses root project with both versions.
  cfg.manifest = *parse_manifest("[package]\nname = \"app\"\ntulia = \"0.2\"\n");
  const auto older_root = check_manifest_versions(cfg, *parse_tulia_version("0.1.0"));
  REQUIRE_FALSE(older_root.has_value());
  CHECK(older_root.error().contains("0.2"));
  CHECK(older_root.error().contains("0.1"));

  // Newer pre-1.0 compiler records a notice for the root project.
  cfg.manifest = *parse_manifest("[package]\nname = \"app\"\ntulia = \"0.1\"\n");
  const auto newer_root = check_manifest_versions(cfg, *parse_tulia_version("0.2.0"));
  REQUIRE(newer_root.has_value());
  REQUIRE(newer_root->size() == 1);
  CHECK(newer_root->front().package_name.empty());
  CHECK(newer_root->front().required.to_string() == "0.1");

  // Dependency manifest discovered above `src/` refuses an older compiler and names the dep.
  cfg.lockfile.packages.push_back(
      LockPackage{.name = "newdep", .version = "1.0.0", .root = "deps/newdep/src", .deps = {}});
  const auto older_dep = check_manifest_versions(cfg, *parse_tulia_version("0.1.0"));
  REQUIRE_FALSE(older_dep.has_value());
  CHECK(older_dep.error().contains("newdep"));
  CHECK(older_dep.error().contains("0.2"));
  CHECK(older_dep.error().contains("0.1"));

  // Dependency manifest discovered directly in package root yields a notice on newer 0.x.
  cfg.lockfile.packages.clear();
  cfg.lockfile.packages.push_back(
      LockPackage{.name = "olddep", .version = "1.0.0", .root = "deps/olddep", .deps = {}});
  const auto newer_dep = check_manifest_versions(cfg, *parse_tulia_version("0.2.0"));
  REQUIRE(newer_dep.has_value());
  REQUIRE(newer_dep->size() == 2);
  CHECK(newer_dep->at(1).package_name == "olddep");

  fs::remove_all(tmp, ec);
}

TEST_CASE("Parser errors name tokens as written and where a bracket opened", "[parser][diag]") {
  DiagnosticEngine diag;
  (void)parse_src("fun main() {\n    if true {\n        println(1);\n\n}\n", diag);
  REQUIRE(diag.diagnostics().size() == 1);
  const auto& open = diag.diagnostics().front();
  CHECK(open.message == "expected '}' closing block, found the end of the file");
  CHECK(open.hint == "the '{' it closes is on line 1");

  DiagnosticEngine same_line;
  (void)parse_src("fun main() { println(1, 2; }\n", same_line);
  REQUIRE(same_line.diagnostics().size() == 1);
  CHECK(same_line.diagnostics().front().message ==
        "expected ')' closing call arguments, found ';'");
  CHECK(same_line.diagnostics().front().hint.empty());

  DiagnosticEngine name;
  (void)parse_src("fun main() { const x = 1 y; }\n", name);
  REQUIRE(!name.diagnostics().empty());
  CHECK(name.diagnostics().front().message.contains("the name 'y'"));
}

TEST_CASE("A misspelled keyword gets a hint that names the keyword", "[parser][diag]") {
  const auto hint_for = [](std::string_view src) {
    DiagnosticEngine diag;
    (void)parse_src(std::string(src), diag);
    REQUIRE_FALSE(diag.diagnostics().empty());
    return diag.diagnostics().front().hint;
  };
  CHECK(hint_for("fun f() -> i64 { retrun 1; }\n") == "did you mean 'return'?");
  CHECK(hint_for("fun main() { if true { } elif false { } }\n") == "did you mean 'else'?");
  CHECK(hint_for("fucn main() { }\n") == "did you mean 'fun'?");
  CHECK(hint_for("struct P { x: i64; fum f(self: *Self) { } }\n") == "did you mean 'fun'?");
  // A name that is no keyword's slip keeps the usual hint.
  CHECK(!hint_for("fun main() { const x = 1 y; }\n").contains("did you mean"));
}

TEST_CASE("A program that is nested too deeply is reported once", "[parser][diag]") {
  const auto repeat = [](std::string_view text, std::size_t count) {
    std::string out;
    for (std::size_t i = 0; i < count; ++i)
      out += text;
    return out;
  };
  const auto body = [](const std::string& text) {
    return "fun main() { " + text + " }\n";
  };
  // What opens a level, what stands in the middle, and what closes it.
  const std::vector<std::array<std::string, 3>> shapes{
      {"(", "1", ")"},         {"[", "1", "]"},
      {"f(", "1", ")"},        {"-", "1", ""},
      {"wait ", "t", ""},      {"", "1", " + a"},
      {"", "a", " ** a"},      {"", "a", ".x"},
      {"", "a", "()"},         {"", "a", " as i64"},
      {"f\"{", "1", "}\""},    {"{", "", "}"},
      {"if true { ", "", "}"}, {"fun[]() { const g = ", "1", "; }"},
      {"for { ", "", "}"},     {":a for x { ", "", "}"},
      {":a { ", "", "}"},      {"const f = fun[]() { ", "", "};"},
  };
  for (const auto& [open, middle, close] : shapes) {
    CAPTURE(open, close);
    const auto nested = [&](std::size_t count) {
      const std::string text = repeat(open, count) + middle + repeat(close, count);
      return body(middle.empty() ? text : "const x = " + text + ";");
    };
    DiagnosticEngine fits;
    (void)parse_src(nested(200), fits);
    CHECK(fits.diagnostics().empty());
    DiagnosticEngine deep;
    (void)parse_src(nested(20'000), deep);
    REQUIRE(deep.diagnostics().size() == 1);
    CHECK(deep.diagnostics().front().code == Code::P0019);
  }
  for (const std::string& text :
       {"type T = " + repeat("[]", 20'000) + "i64;", "type T = " + repeat("*", 20'001) + "i64;",
        "type T = " + repeat("Option![", 20'000) + "i64" + repeat("]", 20'000) + ";",
        body("match 1 { " + repeat("A(", 20'000) + "_" + repeat(")", 20'000) + " => {} }"),
        // A chain below a chain: neither is too long alone.
        body("const x = (" + repeat("a + ", 600) + "a)" + repeat(" + a", 600) + ";")}) {
    DiagnosticEngine deep;
    (void)parse_src(text, deep);
    REQUIRE(deep.diagnostics().size() == 1);
    CHECK(deep.diagnostics().front().code == Code::P0019);
  }
  // Things beside each other are no levels.
  DiagnosticEngine wide;
  (void)parse_src(body(repeat("f((1 + 2), [3]); ", 2'000)), wide);
  CHECK(wide.diagnostics().empty());
}
