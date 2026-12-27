/// @file
/// @brief Language tests: programs that say in comments what must happen.

#ifndef TULIA_TESTS_LANG_LANG_TEST_HPP
#define TULIA_TESTS_LANG_LANG_TEST_HPP

#include "matrix.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tulia::lang_test {

class BatchWorker;

/// @brief What a test must show, taken from its name (`x.reject.tul`).
enum class Kind : std::uint8_t {
  Ok,     ///< Compiles without an error or a warning.
  Reject, ///< Gives exactly the codes marked in it.
  Trap,   ///< Compiles, then stops with a trap.
  Run,    ///< Runs, prints what is in `x.out`, and exits as it should.
  Ir,     ///< Has LLVM IR that satisfies its `CHECK` lines.
};

/// @brief A diagnostic that a test expects, or that the compiler gave.
struct Finding {
  std::string file;     ///< File name, relative to the test.
  std::size_t line = 0; ///< Line, from 1. An expected finding may say 0 for any.
  std::string code;     ///< For example `S0041`.

  /// @brief Orders findings by place, then code.
  auto operator<=>(const Finding&) const = default;
};

/// @brief A file that an example needs beside its own.
struct ExampleFile {
  std::filesystem::path name; ///< Where it lies, e.g. `shapes/area.tul`.
  std::string source;         ///< Its content.
};

/// @brief One test: a file, a directory with a `tulia.toml`, or an example in a document.
struct LangTest {
  std::filesystem::path path = {};                             ///< The file or directory.
  std::filesystem::path entry = {};                            ///< The file with `main`.
  Kind kind = Kind::Ok;                                        ///< What it must show.
  std::vector<std::string> rules = {};                         ///< `rule:` ids.
  std::vector<std::pair<std::string, std::string>> pairs = {}; ///< `pair:` `(holder, use)` cells.
  std::vector<std::string> labels = {};                        ///< `kind:` labels.
  std::vector<std::string> args = {};                          ///< `args:` of the program.
  std::vector<std::string> flags = {};                         ///< `flags:` of the compiler.
  std::filesystem::path input = {};                            ///< `stdin:` file, or empty.
  std::string trap = {};                                       ///< `trap:` code.
  int exit_status = 0;                                         ///< `exit:` status.
  /// `timeout:` of each process. It only has to end a hang: on a small machine that has run out of
  /// memory for its file cache, a program of one second was seen to wait 25 s for the disk.
  std::chrono::seconds timeout{120};
  std::vector<Setting> matrix = {};    ///< `matrix:` settings of further runs.
  std::string processor = {};          ///< `processor:` that it is about; empty for any.
  bool is_test_files = false;          ///< Compiled and run with `tulia test`.
  std::vector<Finding> expected = {};  ///< Codes marked with `//~`.
  std::string source = {};             ///< Program of an example.
  std::vector<ExampleFile> files = {}; ///< Other files of that program.
  std::string output = {};             ///< What an example prints, when it says so.
  /// The messages that an error page gives for its code, holes written as `{name}`: the example's
  /// message for that code must match one of them.
  std::vector<std::string> messages = {};
  std::string message_code = {}; ///< The page's code, for `messages`.
};

/// @brief Tells whether a message matches a pattern of an error page.
/// @param pattern The message as the page gives it; each `{name}` stands for any text of at least
///        one character.
/// @param message The message the compiler or the program printed.
/// @return `true` when it matches.
[[nodiscard]] bool message_matches(std::string_view pattern, std::string_view message);

/// @brief Programs and settings that tests need.
struct Tools {
  std::filesystem::path tulia = {};     ///< Compiler to test.
  std::filesystem::path filecheck = {}; ///< LLVM's FileCheck, for `x.ir.tul`.
  std::string sanitizer = {};           ///< `--asan` or `--race`: run programs built with it.
  bool bless = false;                   ///< Rewrite `x.out` files instead of comparing.
  int rounds = 1;                       ///< How often a program runs with each setting.
  BatchWorker* worker = nullptr;        ///< Optional persistent `tulia --batch` worker.
};

/// @brief What `find_tests` found.
struct TestList {
  std::vector<LangTest> tests;       ///< Tests, ordered by path.
  std::vector<std::string> problems; ///< Files that are not proper tests.
};

/// @brief Finds the tests in a directory, or the one test that a path names.
///
/// A rejected or trapping program without an accepted twin beside it is a problem. The twin has the
/// same name up to the first dot. In documents (`x.md`) every example is a test; see doc_tests().
/// @param root Directory, file, or directory with a `tulia.toml`.
/// @return Tests and problems.
[[nodiscard]] TestList find_tests(const std::filesystem::path& root);

/// @brief Reads what a test file expects.
///
/// A project with files named `*_test.tul` is given to `tulia test`.
/// @param path A test file, or a directory with a `tulia.toml`.
/// @return The test, or what is wrong with it.
[[nodiscard]] std::expected<LangTest, std::string> read_test(const std::filesystem::path& path);

/// @brief Reads the examples of a document.
///
/// The words after "tulia" on the first line of a block say what it must do: `reject=S0041,S0042`
/// gives exactly these codes, `run` runs to its end and prints what a block "text output" after it
/// shows, `trap=RT0010` stops with that code, `test` is a test file whose tests pass, and
/// `ignore=reason` is left out. Without any it compiles, and with a `main` also ends with status
/// 0, or with that of `exit=1`. `file=shapes/area.tul` is a file of the
/// next example that has no such mark, which is then the `main.tul` of a project.
/// @param path A Markdown file, or a `.tul` file with examples in its `///`
///             comments.
/// @return Tests named `file.md:line`, and blocks with a wrong mark.
[[nodiscard]] TestList doc_tests(const std::filesystem::path& path);

/// @brief Reads the examples of all documents and `.tul` files in a directory.
/// @param root Directory or file.
/// @return Tests as from doc_tests().
[[nodiscard]] TestList find_examples(const std::filesystem::path& root);

/// @brief Runs a test.
///
/// A process that reaches the time limit fails the test at once: nothing is started a second time,
/// nor are the other settings of its matrix tried.
/// @param test Test to run.
/// @param tools Programs it needs.
/// @return What went wrong, one entry per line; empty when it passed.
[[nodiscard]] std::vector<std::string> run_test(const LangTest& test, const Tools& tools);

/// @brief Reads a whole file.
/// @param path File to read.
/// @return Its content; empty when it cannot be read.
[[nodiscard]] std::string read_file(const std::filesystem::path& path);

/// @brief Computes the canonical test identifier (e.g. `references/region_ring.run`).
/// @param test Language test or doc example.
/// @param lang_root Absolute or relative path to `tests/lang`.
/// @return Canonical ID used identically in logs, filters, `--list`, and failure summaries.
[[nodiscard]] std::string canonical_id(const LangTest& test,
                                       const std::filesystem::path& lang_root);

/// @brief Computes the sorted, deduplicated kind labels (`rule`, `pair`, `program`, `timing`) of a
///        test from explicit `//@ kind:` headers and test metadata.
/// @param test Language test.
/// @param lang_root Absolute or relative path to `tests/lang`.
/// @return Sorted kind labels.
[[nodiscard]] std::vector<std::string> effective_labels(const LangTest& test,
                                                        const std::filesystem::path& lang_root);

/// @brief Generates a browsable Markdown index of tests grouped by kind and feature directory.
/// @param tests Tests to index.
/// @param lang_root Path to `tests/lang` for canonical IDs.
/// @return Markdown index document.
[[nodiscard]] std::string render_test_index(std::span<const LangTest> tests,
                                            const std::filesystem::path& lang_root);

} // namespace tulia::lang_test

#endif // TULIA_TESTS_LANG_LANG_TEST_HPP
