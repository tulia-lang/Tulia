/// @file
/// @brief The commands and options of `tulia`, its help, and errors for wrong ones.

#include "build_cache.hpp"
#include "parsed_options.hpp"

#include "tulia/driver/driver.hpp"
#include "tulia/support/logger.hpp"

#include <catch2/catch_test_macros.hpp>

#include <expected>
#include <ranges>
#include <sstream>
#include <string>
#include <vector>

using namespace tulia::driver;
using namespace tulia::support;
using tulia::driver_tests::parse;

TEST_CASE("The command line names a command and its files", "[driver]") {
  const auto dump = parse(
      {"build", "--emit=tokens", "--log-level=debug", "--log-filter", "lexer,driver", "input.tul"});
  REQUIRE(dump.has_value());
  CHECK(dump->command == Command::Build);
  CHECK(dump->emit == Emit::Tokens);
  CHECK(dump->log_level == LogLevel::Debug);
  CHECK(has_category(dump->log_categories, LogCategory::Lexer));
  CHECK(has_category(dump->log_categories, LogCategory::Driver));
  CHECK_FALSE(has_category(dump->log_categories, LogCategory::Codegen));
  CHECK(dump->input_files == std::vector<std::string>{"input.tul"});

  const auto run = parse({"run", "-O2", "a.tul", "--", "-x", "run"});
  REQUIRE(run.has_value());
  CHECK(run->command == Command::Run);
  CHECK(run->opt_level == tulia::codegen::OptLevel::O2);
  CHECK(run->run_args == std::vector<std::string>{"-x", "run"});

  const auto build = parse({"build", "--count=alloc,coro", "-o", "x", "a.tul"});
  REQUIRE(build.has_value());
  CHECK(build->command == Command::Build);
  CHECK(build->output_path == "x");
  CHECK(build->profile_alloc);
  CHECK_FALSE(build->profile_region);
  CHECK(build->profile_coro);

  CHECK(build->error_format == tulia::diag::ErrorFormat::Full);
  CHECK(parse({"check", "--error-format=short", "a.tul"})->error_format ==
        tulia::diag::ErrorFormat::Short);

  CHECK(parse({"build"}).has_value());
  CHECK(parse({"check", "a.tul", "b.tul"}).has_value());
  CHECK(parse({"check", "-"}).has_value());
  CHECK(parse({"repl"})->command == Command::Repl);
  CHECK_FALSE(parse({"repl"})->repl_plain);
  CHECK_FALSE(parse({"repl"})->repl_no_history);
  CHECK(parse({"repl", "--plain"})->repl_plain);
  CHECK(parse({"repl", "--no-history"})->repl_no_history);
  CHECK(parse({"repl", "--plain", "--no-history"}).has_value());
  CHECK(parse({"repl"})->repl_root.empty());
  CHECK(parse({"repl", "--root=lib"})->repl_root == "lib");
  CHECK(parse({"build", "--emit", "ast", "-"})->emit == Emit::Ast);
  CHECK(parse({"build", "--emit=hir", "-"})->emit == Emit::Hir);
  CHECK(parse({"build", "--emit=obj", "-"})->emit == Emit::Obj);
  CHECK(parse({})->command == Command::Help);
  CHECK(parse({"--help"})->command == Command::Help);
  CHECK(parse({"--version"})->command == Command::Version);
  CHECK_FALSE(parse({"--version"})->version_verbose);
  CHECK(parse({"--version", "--verbose"})->version_verbose);
  CHECK(parse({"--version", "-vV"})->version_verbose);
  CHECK(parse({"-vV"})->command == Command::Version);
  CHECK(parse({"-vV"})->version_verbose);
  CHECK_FALSE(parse({"--version", "--bogus"}).has_value());
  CHECK_FALSE(parse({"-vV", "a.tul"}).has_value());
  const auto run_help = parse({"run", "--help"});
  CHECK(run_help->command == Command::Help);
  CHECK(run_help->help_topic == Command::Run);
  CHECK(parse({"help", "test"})->help_topic == Command::Test);
  // The overview has no topic; 'help' has a help of its own.
  CHECK_FALSE(parse({})->help_topic.has_value());
  CHECK_FALSE(parse({"--help"})->help_topic.has_value());
  CHECK(parse({"help", "--help"})->help_topic == Command::Help);
  CHECK(parse({"help", "help"})->help_topic == Command::Help);
  std::ostringstream own;
  tulia::driver::print_usage(own, Command::Help);
  CHECK(own.str().starts_with("Usage: tulia help [options] [<command>]"));
}

TEST_CASE("Wrong command lines are rejected", "[driver]") {
  const std::vector<std::vector<const char*>> wrong = {
      {"bogus"},
      {"a.tul"},
      {"--bogus"},
      {"run", "a.tul", "b.tul"},
      {"run", "a.tul", "--bogus"},
      {"run", "a.tul", "-o", "x"},
      {"run", "a.tul", "--emit-comments"},
      {"build", "a.tul", "b.tul"},
      {"build", "a.tul", "-o"},
      {"build", "a.tul", "--count=bogus"},
      {"build", "a.tul", "--", "x"},
      {"test", "--alone"},
      {"check", "--emit-obj", "a.tul"},
      {"check", "--error-format=bogus", "a.tul"},
      {"dump"},
      {"dump", "bogus", "a.tul"},
      {"dump", "ast"},
      {"dump", "ast", "a.tul", "b.tul"},
      {"repl", "a.tul"},
      {"run", "--plain", "a.tul"},
      {"build", "--plain", "a.tul"},
      {"check", "--no-history", "a.tul"},
      {"check", "--root=lib", "a.tul"},
      {"repl", "--root"},
      {"test", "--no-history"},
      {"explain"},
      {"build", "--emit=bogus", "a.tul"},
      {"build", "--emit-obj", "a.tul"},
      {"check", "--emit=ir", "a.tul"},
      {"run", "-O7", "a.tul"},
      {"check", "-O2", "a.tul"},
      {"explain", "--deny-warnings", "S0001"},
      {"help", "bogus"},
      {"run", "--fail-fast=yes", "a.tul"},
      {"run", "--asan", "a.tul"},
      {"run", "--race", "a.tul"},
      {"build", "--asan", "--race", "a.tul"},
  };
  for (const auto& args : wrong) {
    std::string line;
    for (const char* arg : args)
      line += std::string(" ") + arg;
    INFO("tulia" << line);
    CHECK_FALSE(parse(args).has_value());
  }
}

TEST_CASE("Flags that became commands name their replacement", "[driver]") {
  const std::vector<std::pair<const char*, const char*>> replaced = {
      {"--run", "tulia run"},
      {"--repl", "tulia repl"},
      {"--dump-tokens", "tulia build --emit=tokens"},
      {"--dump-ast", "tulia build --emit=ast"},
      {"--emit-hir", "tulia build --emit=hir"},
      {"--emit-ir", "tulia build --emit=ir"},
      {"--no-tokens", "tulia check"},
  };
  for (const auto& [flag, command] : replaced) {
    INFO(flag);
    const auto first = parse({flag, "a.tul"});
    REQUIRE_FALSE(first.has_value());
    CHECK(first.error().contains(command));
    const auto later = parse({"check", "a.tul", flag});
    REQUIRE_FALSE(later.has_value());
    CHECK(later.error().contains(command));
  }
  CHECK(parse({"a.tul"}).error().contains("tulia run a.tul"));
}

TEST_CASE("Every command has its own help, and misspelt words a suggestion", "[driver][cli]") {
  const auto run = [](std::vector<const char*> args) {
    const auto opts = parse(std::move(args));
    REQUIRE(opts.has_value());
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(Driver(*opts).run(in, out, err) == 0);
    CHECK(err.str().empty());
    return out.str();
  };
  for (const char* command : {"run", "build", "check", "test", "explain", "repl", "help"}) {
    INFO(command);
    const std::string help = run({command, "--help"});
    CHECK(help.starts_with(std::string("Usage: tulia ") + command));
    CHECK(run({"help", command}) == help);
    CHECK(run({command, "-h"}) == help);
    // Lines fit a terminal of 80 columns.
    for (const auto line : std::views::split(help, '\n'))
      CHECK(std::string_view(line).size() <= 80);
  }
  CHECK(run({"build", "--help"}).contains("--emit="));
  CHECK_FALSE(run({"check", "--help"}).contains("--emit="));
  CHECK(run({"help"}).contains("'tulia help <command>'"));
  CHECK(run({"--version"}).starts_with("tulia 0.1.0"));
  const std::string verbose = run({"--version", "--verbose"});
  CHECK(verbose.contains("release: 0.1.0\n"));
  CHECK(verbose.contains("commit-hash: "));
  CHECK(verbose.contains("commit-date: "));
  CHECK(verbose.contains("host: "));
  CHECK(run({"-vV"}) == verbose);

  CHECK(parse({"biuld", "a.tul"}).error().contains("did you mean 'build'?"));
  CHECK(parse({"build", "--emti=ir", "a.tul"}).error().contains("did you mean '--emit'?"));
  CHECK(parse({"dump", "ir", "a.tul"})
            .error()
            .contains("'tulia dump ir' is now 'tulia build --emit=ir'"));
  CHECK(parse({"check", "--emit=ir", "a.tul"}).error().contains("'--emit' is for 'tulia build'"));
  CHECK(parse({"check", "--target=aarch64-linux-gnu", "a.tul"}).has_value());
  CHECK(parse({"build", "--emit-obj", "a.tul"}).error().contains("--emit=obj"));
}

TEST_CASE("run, test, and -O0 check for overflow, other builds when told", "[driver]") {
  const auto checks = [](std::vector<const char*> args) {
    args.push_back("a.tul");
    const auto options = parse(std::move(args));
    REQUIRE(options.has_value());
    return checks_overflow(*options);
  };
  CHECK(checks({"run"}));
  CHECK(checks({"run", "-O3"}));
  CHECK(checks({"build"}));
  CHECK(checks({"build", "-O2", "--overflow-checks"}));
  CHECK_FALSE(checks({"build", "-O1"}));
  CHECK_FALSE(checks({"build", "--emit=ir", "-O3"}));
}

TEST_CASE("Limit options validate values and keep the last repeated value", "[driver][cli]") {
  const auto ok = parse(
      {"check", "--error-limit=25", "--warning-limit", "10", "--file-size-limit=64M", "a.tul"});
  REQUIRE(ok.has_value());
  CHECK(ok->error_limit == 25);
  CHECK(ok->warning_limit == 10);
  CHECK(ok->file_size_limit == (std::uintmax_t{64} << 20U));

  const auto zero =
      parse({"check", "--error-limit=0", "--warning-limit=0", "--file-size-limit=0", "a.tul"});
  REQUIRE(zero.has_value());
  CHECK(zero->error_limit == 0);
  CHECK(zero->warning_limit == 0);
  CHECK(zero->file_size_limit == 0);

  // Repeated options keep the last value.
  const auto repeated =
      parse({"check", "--error-limit=5", "--error-limit=42", "--warning-limit=3",
             "--warning-limit=7", "--file-size-limit=1M", "--file-size-limit=2M", "a.tul"});
  REQUIRE(repeated.has_value());
  CHECK(repeated->error_limit == 42);
  CHECK(repeated->warning_limit == 7);
  CHECK(repeated->file_size_limit == (std::uintmax_t{2} << 20U));

  // Missing, negative, and malformed values are rejected.
  CHECK_FALSE(parse({"check", "--error-limit"}).has_value());
  CHECK_FALSE(parse({"check", "--error-limit=-1", "a.tul"}).has_value());
  CHECK_FALSE(parse({"check", "--error-limit=abc", "a.tul"}).has_value());
  CHECK_FALSE(parse({"check", "--warning-limit"}).has_value());
  CHECK_FALSE(parse({"check", "--warning-limit=-2", "a.tul"}).has_value());
  CHECK_FALSE(parse({"check", "--warning-limit=xyz", "a.tul"}).has_value());
  CHECK_FALSE(parse({"check", "--file-size-limit"}).has_value());
  CHECK_FALSE(parse({"check", "--file-size-limit=10X", "a.tul"}).has_value());
  CHECK_FALSE(parse({"check", "--file-size-limit=-5M", "a.tul"}).has_value());

  // Command scope checks.
  CHECK_FALSE(parse({"cache", "--error-limit=10"}).has_value());
  CHECK_FALSE(parse({"cache", "--warning-limit=10"}).has_value());
  CHECK(parse({"repl", "--file-size-limit=8M"}).has_value());
}

TEST_CASE("Version formatting and cache identity reflect commit and dirty state",
          "[driver][version]") {
  const VersionInfo tagged{
      .version = "0.1.0",
      .commit = "1234567890abcdef1234567890abcdef12345678",
      .commit_date = "2026-12-30",
      .host = "x86_64-pc-linux-gnu",
      .dirty = false,
      .tagged_release = true,
  };
  CHECK(format_version_text(tagged, false) == "tulia 0.1.0");
  CHECK(format_version_text(tagged, true) ==
        "tulia 0.1.0\n"
        "release: 0.1.0\n"
        "commit-hash: 1234567890abcdef1234567890abcdef12345678\n"
        "commit-date: 2026-12-30\n"
        "host: x86_64-pc-linux-gnu");

  VersionInfo dev = tagged;
  dev.tagged_release = false;
  CHECK(format_version_text(dev, false) == "tulia 0.1.0 (12345678)");
  CHECK_FALSE(format_version_text(dev, true).contains("modified:"));

  VersionInfo dirty = dev;
  dirty.dirty = true;
  CHECK(format_version_text(dirty, false) == "tulia 0.1.0 (12345678+modified)");
  CHECK(format_version_text(dirty, true).contains("\nmodified: true"));

  const VersionInfo tarball{
      .version = "0.1.0",
      .commit = "unknown",
      .commit_date = "unknown",
      .host = "aarch64-unknown-linux-gnu",
      .dirty = false,
      .tagged_release = false,
  };
  CHECK(format_version_text(tarball, false) == "tulia 0.1.0 (unknown)");
  CHECK(format_version_text(tarball, true).contains("commit-hash: unknown"));

  CHECK(format_compiler_identity("0.1.0", "aaaa", false) !=
        format_compiler_identity("0.1.0", "bbbb", false));
  CHECK(format_compiler_identity("0.1.0", "aaaa", false) !=
        format_compiler_identity("0.1.0", "aaaa", true));
}
