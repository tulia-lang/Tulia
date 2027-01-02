/// @file
/// @brief CLI argument parsing and frontend driver orchestration.

#ifndef TULIA_DRIVER_DRIVER_HPP
#define TULIA_DRIVER_DRIVER_HPP

#include "tulia/codegen/pass_pipeline.hpp"
#include "tulia/diag/diagnostic.hpp"
#include "tulia/support/file_read.hpp"
#include "tulia/support/logger.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <istream>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

/// @brief Command-line interface parsing and compiler session driver.
namespace tulia::driver {

/// @brief What one run of `tulia` does.
enum class Command : std::uint8_t {
  Help,        ///< `help`, `--help`, or no command: print the usage.
  Version,     ///< `--version` or `-vV`: print the version.
  Run,         ///< `run`: compile in memory and execute `main()`.
  Build,       ///< `build`: make an executable, or what `--emit` names.
  Check,       ///< `check`: report errors only.
  Test,        ///< `test`: build and run the functions marked `@[test]`.
  Explain,     ///< `explain`: print what codes mean.
  Repl,        ///< `repl`: read, evaluate, print.
  Cache,       ///< `cache`: show, empty, or trim the cache of compiled modules.
  Batch,       ///< Internal persistent worker mode (`tulia --batch`).
  ReplSession, ///< Internal persistent REPL session child (`tulia --repl-session <rfd> <wfd>`).
};

/// @brief What `tulia build` makes (`--emit`).
enum class Emit : std::uint8_t {
  Exe,    ///< An executable (the default).
  Obj,    ///< An object file and its `.tulia.mod`.
  Ir,     ///< LLVM IR, as text.
  Hir,    ///< The typed HIR, as text.
  Ast,    ///< The syntax tree, as text.
  Tokens, ///< The tokens, one per line.
  Layout, ///< Sizes of types and stack frames, as text.
};

/// @brief Tells whether @p emit is printed as text.
/// @param emit What `--emit` names.
/// @return `true` for all but an executable and an object file.
[[nodiscard]] constexpr bool is_text(Emit emit) {
  return emit != Emit::Exe && emit != Emit::Obj;
}

/// @brief What a trap prints of the calls that led to it (`--trace`).
enum class TraceLevel : std::uint8_t {
  None,  ///< Nothing: no line tables, no more unwind data than LLVM needs, and no symbols.
  Names, ///< The name of each function.
  Lines, ///< Names, and the file and line of each call.
};

/// @brief Parsed command line.
struct DriverOptions {
  Command command = Command::Help; ///< What to do.
  /// For `Help`: the command whose help to print, `Help` itself included; none for the overview.
  std::optional<Command> help_topic;
  Emit emit = Emit::Exe; ///< `--emit` of `build`.
  std::vector<std::string>
      input_files;                   ///< Source files, `-` for standard input; codes for `explain`.
  std::vector<std::string> run_args; ///< Arguments after `--`, for the program.
  std::string output_path;           ///< Value of `-o`, or empty.
  std::string fuzz_entry;            ///< Internal `--fuzz-entry=NAME` for libFuzzer targets.
  int repl_read_fd = -1;             ///< Internal `--repl-session` protocol read descriptor.
  int repl_write_fd = -1;            ///< Internal `--repl-session` protocol write descriptor.
  int repl_ctrl_read_fd = -1;        ///< Internal `--repl-session` control read descriptor.
  int repl_ctrl_write_fd = -1;       ///< Internal `--repl-session` control write descriptor.
  std::string std_path;              ///< Value of `--std-path`, or empty.
  std::string cache_dir;             ///< `--cache-dir`, or empty.
  std::string cache_limit;           ///< `--cache-limit`, such as `2G`, or empty.
  bool cache_clean = false;          ///< `cache --clean`: empty the cache.
  bool cache_trim = false;           ///< `cache --trim`: trim it to its limit now.
  bool repl_plain = false;           ///< `repl --plain`: force plain line mode.
  std::string repl_root;             ///< `repl --root=<dir>`: where modules are looked up.
  bool repl_no_history = false;      ///< `repl --no-history`: disable history file I/O.
  bool version_verbose = false;      ///< `--version --verbose` or `-vV`: print build details.
  bool fail_fast = false;            ///< `--fail-fast`: stop at the first failed test.
  std::string test_filter;           ///< `--filter`: part of the names of the tests to run.
  std::chrono::seconds test_timeout{10}; ///< `--timeout` of each test; 0 for none.
  std::size_t test_jobs = 0;             ///< `--jobs` for `test`; 0 for all cores.
  codegen::Sanitizer sanitizer = codegen::Sanitizer::None;  ///< `--asan` or `--race`.
  diag::ErrorFormat error_format = diag::ErrorFormat::Full; ///< `--error-format`.
  std::size_t error_limit = 100;   ///< `--error-limit`: max errors printed (`0` = all).
  std::size_t warning_limit = 100; ///< `--warning-limit`: max warnings printed (`0` = all).
  std::uintmax_t file_size_limit =
      support::kDefaultFileSizeLimit; ///< `--file-size-limit`: max source file size (`0` = all).
  bool deny_warnings = false;         ///< `--deny-warnings`: a warning fails like an error.
  bool alone = false;                 ///< `--alone`: leave out the other files of the folder.
  bool allow_unused = false;          ///< `--allow-unused`: `build` goes on past unused names.
  bool check_deps = false; ///< `--check-deps`: also check imported foreign module bodies.
  codegen::OptLevel opt_level = codegen::OptLevel::O0; ///< `-O0` to `-O3`.
  bool emit_debug_info = false;                        ///< Emit DWARF v5 debug info (`-g`).
  std::optional<TraceLevel> trace;                     ///< `--trace`; see trace_level().
  std::string target;           ///< `--target`, a triple, or empty for this machine.
  std::string target_cpu;       ///< `--target-cpu`, or empty for the default.
  std::string linker;           ///< `--linker`, or empty to choose one.
  std::string profile;          ///< `--profile`, or empty for `dev`.
  std::set<std::string> given;  ///< Options written on the command line, by name.
  bool overflow_checks = false; ///< `--overflow-checks`; see checks_overflow().
  bool frame_pointers = false;  ///< Preserve frame pointers (`--frame-pointers`).
  bool profile_alloc = false;   ///< Enable allocation telemetry (`--count=alloc`).
  bool profile_region = false;  ///< Enable region telemetry (`--count=region`).
  bool profile_coro = false;    ///< Enable coroutine telemetry (`--count=coro`).
  bool instrument_functions =
      false; ///< Emit function entry/exit tracing (`--instrument-functions`).
  support::LogLevel log_level = support::LogLevel::Off; ///< Active logging severity threshold.
  support::LogCategory log_categories =
      support::LogCategory::All; ///< Enabled logging subsystem filter.
};

/// @brief What a trap prints of the calls that led to it.
/// @param options Command line.
/// @return `--trace` when given; otherwise lines for `run`, `test`, and `-O0`, and names at the
///         other levels.
[[nodiscard]] constexpr TraceLevel trace_level(const DriverOptions& options) {
  if (options.trace)
    return *options.trace;
  return options.command == Command::Run || options.command == Command::Test ||
                 options.opt_level == codegen::OptLevel::O0
             ? TraceLevel::Lines
             : TraceLevel::Names;
}

/// @brief The processor to make code for.
/// @param options Command line.
/// @return `--target-cpu` (or `target-cpu` from tulia.toml) when given; `native` for `run` and
///         `test`, which make code only for this machine; otherwise empty, for the architecture's
///         baseline.
[[nodiscard]] inline std::string target_cpu_name(const DriverOptions& options) {
  if (options.target_cpu.empty() &&
      (options.command == Command::Run || options.command == Command::Test))
    return "native";
  return options.target_cpu;
}

/// @brief Tells whether integer arithmetic stops the program when a result does not fit, instead of
///        wrapping.
/// @param options Command line.
/// @return `true` for `run`, `test`, `-O0`, and `--overflow-checks`.
[[nodiscard]] constexpr bool checks_overflow(const DriverOptions& options) {
  return options.overflow_checks || options.command == Command::Run ||
         options.command == Command::Test || options.opt_level == codegen::OptLevel::O0;
}

/// @brief Parses CLI arguments into DriverOptions.
/// @param argc Argument count (including program name at index `0`).
/// @param argv Argument strings.
/// @return The options, or what is wrong with the command line.
[[nodiscard]] std::expected<DriverOptions, std::string> parse_cli_args(int argc,
                                                                       const char* const* argv);

/// @brief Writes the help of `tulia` or of one command to @p out.
/// @param out Destination output stream.
/// @param topic The command, or none for the list of commands.
void print_usage(std::ostream& out, std::optional<Command> topic = std::nullopt);

/// @brief Build-time version and git identity metadata embedded in `tulia`.
struct VersionInfo {
  std::string_view version;     ///< Release version, such as `"0.1.0"`.
  std::string_view commit;      ///< Full git commit hash, or `"unknown"`.
  std::string_view commit_date; ///< ISO commit date (`YYYY-MM-DD`), or `"unknown"`.
  std::string_view host;        ///< Host target triple.
  bool dirty = false;           ///< `true` when built from a modified checkout.
  bool tagged_release = false;  ///< `true` when built from a clean matching release tag.
};

/// @brief Returns the embedded VersionInfo for the running `tulia` binary.
/// @return Populated version metadata including the host target triple.
[[nodiscard]] VersionInfo build_version_info();

/// @brief Formats version metadata as either the concise single line or verbose key-value lines.
/// @param info Version and git metadata to format.
/// @param verbose When `true`, appends `release`, `commit-hash`, `commit-date`, `host`, and
///        (when modified) `modified` lines.
/// @return Formatted version string without a trailing newline.
[[nodiscard]] std::string format_version_text(const VersionInfo& info, bool verbose = false);

/// @brief Gives the version of `tulia`.
/// @param verbose When `true`, prints verbose build details (`--version --verbose` / `-vV`).
/// @return Concise line such as `tulia 0.1.0` or `tulia 0.1.0 (35496c0d)`, or verbose multi-line
///         metadata.
[[nodiscard]] std::string version_text(bool verbose = false);

/// @brief Runs one command of `tulia`.
class Driver {
public:
  /// @brief Constructs a driver configured with @p options.
  /// @param options Parsed command line.
  explicit Driver(DriverOptions options = {});

  /// @brief Executes the command.
  /// @param in Standard input: the source when a file is named `-`, or the REPL's.
  /// @param out Receives what the command prints.
  /// @param err Receives errors and warnings.
  /// @param log_sink Receives log messages (defaults to @p err when `nullptr`).
  /// @return Status of the program for `run`; otherwise `0`, or `1` on an error.
  [[nodiscard]] int run(std::istream& in, std::ostream& out, std::ostream& err,
                        std::ostream* log_sink = nullptr);

private:
  /// @brief Fills the options that the command line leaves open from the profile and the project's
  ///        `tulia.toml`.
  /// @return Nothing, or why the profile or `tulia.toml` is wrong.
  std::expected<void, std::string> settings_from_project();

  DriverOptions options_;
};

} // namespace tulia::driver

#endif // TULIA_DRIVER_DRIVER_HPP
