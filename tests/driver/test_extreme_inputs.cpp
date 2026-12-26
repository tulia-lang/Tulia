/// @file
/// @brief Boundary and extreme-input regression tests for `slangc` limits and slow paths.

#include "../support/temp_dir.hpp"

#include "slang/driver/driver.hpp"
#include "slang/support/compiler.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

namespace fs = std::filesystem;

/// @brief Runs `slangc check` on an in-memory program via `<stdin>` with customizable options.
/// @param src Complete source text.
/// @param adjust Optional callback modifying DriverOptions.
/// @return Pair `{exit_code, stderr_text}`.
std::pair<int, std::string>
check_stdin(const std::string& src,
            const std::function<void(slang::driver::DriverOptions&)>& adjust = {}) {
  slang::driver::DriverOptions opts;
  opts.command = slang::driver::Command::Check;
  opts.std_path = SLANG_SOURCE_STD_DIR;
  opts.input_files = {"-"};
  if (adjust)
    adjust(opts);
  slang::driver::Driver driver(opts);
  std::istringstream in(src);
  std::ostringstream out;
  std::ostringstream err;
  const int rc = driver.run(in, out, err);
  return {rc, err.str()};
}

/// @brief Builds a program with @p depth nested `for` loops (each with a `finally` block and a
///        moved local) to verify linear-time ownership and borrow analysis.
/// @param depth Number of nested loops.
/// @return Complete `simple_lang` source.
std::string make_nested_loops(int depth) {
  std::string src = "fun main() {\n";
  for (int i = 0; i < depth; ++i) {
    src += "for _ <- 0..1 {\n";
    src += "var s" + std::to_string(i) + " = String(\"x\");\n";
    src += "drop(move s" + std::to_string(i) + ");\n";
  }
  for (int i = 0; i < depth; ++i)
    src += "} finally { _ = 0; }\n";
  src += "}\n";
  return src;
}

} // namespace

TEST_CASE("Approved compiler limits enforce exact limit and limit+1 boundaries",
          "[driver][limits]") {
  // 1. Syntax nesting (P0019): 1000 accepted, 1001 rejected.
  // `fun main() { const x = (((...0...))); _ = x; }` — the function body block (1), outer
  // parse_expr (1), and each nested '(' (998) total 1000 levels; 999 parens hits 1001.
  {
    const auto make_parens = [](std::size_t n) {
      return "fun main() { const x = " + std::string(n, '(') + "0" + std::string(n, ')') +
             "; _ = x; }\n";
    };
    const auto [ok_rc, ok_err] = check_stdin(make_parens(998));
    INFO("nesting 1000 stderr:\n" << ok_err);
    CHECK(ok_rc == 0);

    const auto [bad_rc, bad_err] = check_stdin(make_parens(999));
    INFO("nesting 1001 stderr:\n" << bad_err);
    CHECK(bad_rc == 1);
    CHECK(bad_err.contains("P0019"));
  }

  // 2. Type-argument nesting (S0021): 100-deep generic type AND generic function call accepted;
  //    101-deep rejected.
  {
    const auto make_nested_type = [](int depth) {
      std::string ty;
      for (int i = 0; i < depth; ++i)
        ty += "Box![";
      ty += "i64";
      ty.append(static_cast<std::size_t>(depth), ']');
      return "struct Box![T] { v: *T; }\n"
             "fun id![T](x: *T) -> *T { return x; }\n"
             "fun use_it(p: *" +
             ty + ") { _ = id(p); }\nfun main() {}\n";
    };
    const auto [ok_rc, ok_err] = check_stdin(make_nested_type(100));
    INFO("type nesting 100 stderr:\n" << ok_err);
    CHECK(ok_rc == 0);

    const auto [bad_rc, bad_err] = check_stdin(make_nested_type(101));
    INFO("type nesting 101 stderr:\n" << bad_err);
    CHECK(bad_rc == 1);
    CHECK(bad_err.contains("S0021"));
  }

  // 3. Identifier length (L0012): 1000 bytes accepted, 1001 bytes rejected.
  {
    const std::string id1000(1000, 'a');
    const auto [ok_rc, ok_err] =
        check_stdin("fun main() { const " + id1000 + " = 1; _ = " + id1000 + "; }\n");
    INFO("ident 1000 stderr:\n" << ok_err);
    CHECK(ok_rc == 0);

    const std::string id1001(1001, 'a');
    const auto [bad_rc, bad_err] = check_stdin("fun main() { const " + id1001 + " = 1; }\n");
    INFO("ident 1001 stderr:\n" << bad_err);
    CHECK(bad_rc == 1);
    CHECK(bad_err.contains("L0012"));
    CHECK(bad_err.size() < 800);
  }

  // 4. File-size limit (--file-size-limit): exact limit accepted, limit+1 rejected for both file
  //    and stdin.
  {
    const std::string base = "fun main() {}\n";
    const std::string exact = base + std::string(1024 - base.size(), ' ');
    const std::string over = exact + " ";

    const auto [stdin_ok, stdin_ok_err] =
        check_stdin(exact, [](auto& opts) { opts.file_size_limit = 1024; });
    CHECK(stdin_ok == 0);
    CHECK(stdin_ok_err.empty());

    const auto [stdin_bad, stdin_bad_err] =
        check_stdin(over, [](auto& opts) { opts.file_size_limit = 1024; });
    CHECK(stdin_bad == 1);
    CHECK(stdin_bad_err.contains("file-size limit"));

    const fs::path tmp = slang::test_support::unique_temp_dir("slang_file_size_limit");
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    const fs::path ok_file = tmp / "ok.sl";
    const fs::path bad_file = tmp / "bad.sl";
    std::ofstream(ok_file, std::ios::binary) << exact;
    std::ofstream(bad_file, std::ios::binary) << over;

    const auto run_file = [](const fs::path& p) {
      slang::driver::DriverOptions opts;
      opts.command = slang::driver::Command::Check;
      opts.std_path = SLANG_SOURCE_STD_DIR;
      opts.file_size_limit = 1024;
      opts.input_files = {p.string()};
      slang::driver::Driver driver(opts);
      std::istringstream in;
      std::ostringstream out;
      std::ostringstream err;
      return std::pair{driver.run(in, out, err), err.str()};
    };
    CHECK(run_file(ok_file).first == 0);
    const auto [f_rc, f_err] = run_file(bad_file);
    CHECK(f_rc == 1);
    CHECK(f_err.contains("file-size limit"));
    fs::remove_all(tmp, ec);
  }

  // 5. Error display limit (--error-limit): 100 shown without note, 101 omits 1, 0 shows all.
  {
    const auto make_errors = [](int count) {
      std::string src = "fun main() {\n";
      for (int i = 0; i < count; ++i)
        src += "const x" + std::to_string(i) + ": i64 = \"bad\";\n";
      src += "}\n";
      return src;
    };
    const auto [rc100, err100] = check_stdin(make_errors(100));
    CHECK(rc100 == 1);
    CHECK_FALSE(err100.contains("omitted"));

    const auto [rc101, err101] = check_stdin(make_errors(101));
    CHECK(rc101 == 1);
    CHECK(err101.contains("omitted 1 more error"));

    const auto [rc_all, err_all] =
        check_stdin(make_errors(101), [](auto& opts) { opts.error_limit = 0; });
    CHECK(rc_all == 1);
    CHECK_FALSE(err_all.contains("omitted"));
  }

  // 6. Warning display limit (--warning-limit): 100 shown without note, 101 omits 1, 0 shows all,
  //    and --deny-warnings still fails.
  {
    const auto make_warnings = [](int count) {
      std::string src = "fun f(";
      for (int i = 0; i < count; ++i) {
        if (i > 0)
          src += ", ";
        src += "p" + std::to_string(i) + ": i64";
      }
      src += ") {}\nfun main() { f(";
      for (int i = 0; i < count; ++i) {
        if (i > 0)
          src += ", ";
        src += '0';
      }
      src += "); }\n";
      return src;
    };
    const auto [rc100, err100] = check_stdin(make_warnings(100));
    CHECK(rc100 == 0);
    CHECK_FALSE(err100.contains("omitted"));

    const auto [rc101, err101] = check_stdin(make_warnings(101));
    CHECK(rc101 == 0);
    CHECK(err101.contains("omitted 1 more warning"));

    const auto [rc_deny, err_deny] = check_stdin(make_warnings(101), [](auto& opts) {
      opts.warning_limit = 5;
      opts.deny_warnings = true;
    });
    CHECK(rc_deny == 1);
    CHECK(err_deny.contains("omitted 96 more warnings"));
    CHECK(err_deny.contains("--deny-warnings"));
  }
}

TEST_CASE("Extreme inputs stay fast and bounded in output size", "[driver][limits]") {
  // 1. Oversized fixed-width integer literal (200k digits) in const, unary neg, and match pattern.
  {
    const std::string huge(200'000, '9');
    const std::string src = "const C: i64 = " + huge +
                            ";\n"
                            "fun main() {\n"
                            "    const a: i64 = " +
                            huge +
                            ";\n"
                            "    const b: i64 = -" +
                            huge +
                            ";\n"
                            "    match a {\n"
                            "        " +
                            huge +
                            " => {},\n"
                            "        _ => {},\n"
                            "    }\n"
                            "    _ = b;\n"
                            "}\n";
    const auto t0 = std::chrono::steady_clock::now();
    const auto [rc, err] = check_stdin(src);
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    INFO("200k-digit literal took " << elapsed_ms << " ms, err bytes=" << err.size());
    CHECK(rc == 1);
    CHECK(err.contains("S0004"));
    CHECK(elapsed_ms < 5000);
    CHECK(err.size() < 4096);
  }

  // 2. 5,000 unused parameters (W0008 flood) stays bounded.
  {
    std::string src = "fun many(";
    for (int i = 0; i < 5000; ++i) {
      if (i > 0)
        src += ", ";
      src += "p" + std::to_string(i) + ": i64";
    }
    src += ") {}\nfun main() {}\n";
    const auto t0 = std::chrono::steady_clock::now();
    const auto [rc, err] = check_stdin(src);
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    INFO("5000 params took " << elapsed_ms << " ms, err bytes=" << err.size());
    CHECK(rc == 0);
    CHECK(err.contains("omitted"));
    CHECK(elapsed_ms < 5000);
    CHECK(err.size() < std::size_t{64} * 1024);
  }

  // 3. One error on a 1 MB line produces compact truncated output.
  {
    const std::string pad(500'000, ' ');
    const std::string src = "fun main() {" + pad + "const x: i64 = \"no\";" + pad + "}\n";
    const auto t0 = std::chrono::steady_clock::now();
    const auto [rc, err] = check_stdin(src);
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    INFO("1 MB line took " << elapsed_ms << " ms, err bytes=" << err.size());
    CHECK(rc == 1);
    CHECK(err.contains("S0010"));
    CHECK(err.contains("..."));
    CHECK(elapsed_ms < 5000);
    CHECK(err.size() < 2048);
  }

  // 4. 40 nested loops + finally with per-level moved locals scales linearly (issue #32).
  {
    const std::string loops20 = make_nested_loops(20);
    const std::string loops40 = make_nested_loops(40);
    const auto t0 = std::chrono::steady_clock::now();
    const auto [rc20, err20] = check_stdin(loops20);
    const auto t1 = std::chrono::steady_clock::now();
    const auto [rc40, err40] = check_stdin(loops40);
    const auto t2 = std::chrono::steady_clock::now();
    const auto ms20 = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
    const auto ms40 = std::chrono::duration_cast<std::chrono::milliseconds>(t2 - t1).count();
    INFO("20 loops: " << ms20 << " ms, 40 loops: " << ms40 << " ms\nerr40:\n" << err40);
    CHECK(rc20 == 0);
    CHECK(rc40 == 0);
    CHECK(ms40 < 5000);
    // Linear scaling check (allow fixed startup floor of 100 ms).
    CHECK(ms40 <= std::max<long long>(ms20 * 4, 250));
  }

  // 5. Large whitespace + newline input (2 MB) parses and checks quickly.
  {
    std::string src;
    src.reserve(2'000'032);
    for (int i = 0; i < 100'000; ++i)
      src += "                   \n";
    src += "fun main() {}\n";
    const auto t0 = std::chrono::steady_clock::now();
    const auto [rc, err] = check_stdin(src);
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    INFO("2 MB blanks took " << elapsed_ms << " ms");
    CHECK(rc == 0);
    CHECK(err.empty());
    CHECK(elapsed_ms < 5000);
  }
}

TEST_CASE("slangc exits cleanly on OOM instead of aborting", "[driver][limits]") {
#if SLANG_HAS_ASAN
  WARN("SKIP: AddressSanitizer reserves multi-TB virtual address space, incompatible with "
       "RLIMIT_AS (covered in non-ASan GCC and Release builds)");
#else
  // Create a 30 MB dense comment file and invoke slangc with --file-size-limit=0 under a tight
  // address-space cap so allocation fails inside std::new_handler.
  const fs::path tmp = slang::test_support::unique_temp_dir("slang_compiler_oom");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp, ec);
  const fs::path huge_sl = tmp / "huge.sl";
  {
    std::ofstream out(huge_sl, std::ios::binary);
    out << "//";
    const std::string block(1024 * 1024, 'a');
    for (int i = 0; i < 64; ++i)
      out << block;
    out << "\nfun main() {}\n";
  }

  int err_pipe[2]{-1, -1};
  REQUIRE(::pipe(err_pipe) == 0);
  const pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    (void)::dup2(err_pipe[1], STDERR_FILENO);
    ::close(err_pipe[0]);
    ::close(err_pipe[1]);
    struct rlimit rl{};
    if (::getrlimit(RLIMIT_AS, &rl) == 0) {
      rl.rlim_cur = std::min<rlim_t>(rl.rlim_max, rlim_t{192} << 20U);
      (void)::setrlimit(RLIMIT_AS, &rl);
    }
    std::string bin = SLANGC_EXECUTABLE;
    std::string cmd = "check";
    std::string opt = "--file-size-limit=0";
    std::string file = huge_sl.string();
    char* argv[] = {bin.data(), cmd.data(), opt.data(), file.data(), nullptr};
    ::execv(bin.c_str(), argv);
    ::_exit(127);
  }
  ::close(err_pipe[1]);
  std::string err_text;
  char buf[512];
  for (ssize_t n = 0; (n = ::read(err_pipe[0], buf, sizeof buf)) > 0;)
    err_text.append(buf, static_cast<std::size_t>(n));
  ::close(err_pipe[0]);
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  fs::remove_all(tmp, ec);

  INFO("slangc OOM stderr:\n" << err_text);
  // Must exit cleanly with status 1 (never SIGABRT / SIGSEGV) and report error[oom].
  CHECK(WIFEXITED(status));
  CHECK(WEXITSTATUS(status) == 1);
  CHECK(err_text.contains("error[oom]:"));
#endif
}
