/// @file
/// @brief Exhaustive point-by-point runtime fault-injection and OS `setrlimit` tests.
///
/// Compiles small `simple_lang` programs against the fault-injecting runtime archive
/// (`slang_rt_fault` / `slang_rt_fault_asan`), counts every resource request of a given kind, and
/// replays the program failing request `1, 2, ..., total` both once and persistently. Every run
/// must either exit cleanly after handling `Err(...)` (with zero ASan/LSan errors) or terminate
/// with its documented runtime trap (`RT0003` or `RT0018`) and never crash, hang, or hit
/// `std::terminate`.

#include "../support/temp_dir.hpp"

#include "slang/driver/driver.hpp"
#include "slang/support/compiler.h"

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <poll.h>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;

/// @brief Restores an environment variable on scope exit.
class ScopedEnv {
public:
  /// @brief Sets environment variable @p key to @p value, saving any prior value.
  /// @param key Variable name.
  /// @param value Value to install.
  ScopedEnv(const char* key, const std::string& value) : key_(key) {
    if (const char* const prev = std::getenv(key))
      previous_ = prev;
    (void)::setenv(key_.c_str(), value.c_str(), 1);
  }

  ~ScopedEnv() {
    if (previous_.has_value())
      (void)::setenv(key_.c_str(), previous_->c_str(), 1);
    else
      (void)::unsetenv(key_.c_str());
  }

  ScopedEnv(const ScopedEnv&) = delete;
  ScopedEnv& operator=(const ScopedEnv&) = delete;

private:
  std::string key_;
  std::optional<std::string> previous_;
};

/// @brief Temporary directory removed automatically when leaving scope.
struct TempDir {
  fs::path path;

  explicit TempDir(std::string_view tag) : path(slang::test_support::unique_temp_dir(tag)) {
    std::error_code ec;
    fs::remove_all(path, ec);
    fs::create_directories(path, ec);
  }

  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
};

/// @brief Outcome of running a compiled test binary in a child process.
struct ChildResult {
  bool exited = false;
  int exit_code = -1;
  int term_signal = 0;
  bool timed_out = false;
  std::string stderr_text;
};

/// @brief Compiles @p src into `<dir>/program`, linked against the fault-injecting runtime.
/// @param dir Working directory holding source, symlinked runtime archive, and output executable.
/// @param src Complete `main.sl` source.
/// @param use_asan Whether to link against `slang_rt_fault_asan` (if built) with `--asan`.
/// @return Path to the built executable, or empty path on compile failure.
fs::path build_fault_program(const fs::path& dir, std::string_view src, bool use_asan) {
  const fs::path main_sl = dir / "main.sl";
  std::ofstream(main_sl) << src;

  const fs::path lib_dir = dir / "rt_lib";
  std::error_code ec;
  fs::create_directories(lib_dir, ec);

  slang::driver::DriverOptions opts;
  opts.command = slang::driver::Command::Build;
  opts.allow_unused = true;
  opts.std_path = SLANG_SOURCE_STD_DIR;
  opts.output_path = (dir / "program").string();
  opts.input_files = {main_sl.string()};

#if defined(SLANG_FAULT_ASAN_RT_ARCHIVE)
  const bool with_asan = use_asan && std::string_view(SLANG_FAULT_ASAN_RT_ARCHIVE).size() > 0;
#else
  (void)use_asan;
  constexpr bool with_asan = false;
#endif
  if (with_asan) {
#if defined(SLANG_FAULT_ASAN_RT_ARCHIVE)
    fs::create_symlink(SLANG_FAULT_ASAN_RT_ARCHIVE, lib_dir / "libslang_rt_asan.a", ec);
    opts.sanitizer = slang::codegen::Sanitizer::Address;
#endif
  } else {
    fs::create_symlink(SLANG_FAULT_RT_ARCHIVE, lib_dir / "libslang_rt.a", ec);
    fs::create_symlink(SLANG_BIGINT_ARCHIVE, lib_dir / "libslang_bigint.a", ec);
  }

  const ScopedEnv lib_env("SLANG_LIB_DIR", lib_dir.string());
  slang::driver::Driver driver(opts);
  std::istringstream in;
  std::ostringstream out;
  std::ostringstream err;
  const int rc = driver.run(in, out, err);
  INFO("build stderr: " << err.str());
  REQUIRE(rc == 0);
  REQUIRE(fs::exists(opts.output_path));
  return opts.output_path;
}

/// @brief Spawns @p exe directly via `fork`/`execv`, capturing stderr with a bounded timeout.
/// @param exe Executable path.
/// @param cwd Working directory for the child.
/// @param env Extra environment `KEY=VAL` overrides.
/// @param child_setup Optional hook invoked in the child after `fork` (e.g. `setrlimit`).
/// @param timeout_ms Maximum wall time before killing the child.
/// @return Collected exit/signal status and stderr text.
ChildResult run_child(const fs::path& exe, const fs::path& cwd,
                      const std::vector<std::pair<std::string, std::string>>& env,
                      const std::function<void()>& child_setup = {}, int timeout_ms = 10'000) {
  int err_pipe[2]{-1, -1};
  REQUIRE(::pipe(err_pipe) == 0);
  int out_devnull = ::open("/dev/null", O_WRONLY);
  REQUIRE(out_devnull >= 0);

  const pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    // Avoid Ubuntu apport ~3.4 s crash-pipe stall on expected RT0003/RT0018 aborts.
    struct rlimit core_rl{};
    if (::getrlimit(RLIMIT_CORE, &core_rl) == 0 && core_rl.rlim_max >= 1) {
      core_rl.rlim_cur = 1;
      (void)::setrlimit(RLIMIT_CORE, &core_rl);
    }
    (void)::dup2(out_devnull, STDOUT_FILENO);
    (void)::dup2(err_pipe[1], STDERR_FILENO);
    ::close(out_devnull);
    ::close(err_pipe[0]);
    ::close(err_pipe[1]);
    if (::chdir(cwd.c_str()) != 0)
      ::_exit(126);
    for (const auto& [k, v] : env)
      (void)::setenv(k.c_str(), v.c_str(), 1);
    if (child_setup)
      child_setup();
    std::string exe_str = exe.string();
    char* argv[] = {exe_str.data(), nullptr};
    ::execv(exe_str.c_str(), argv);
    ::_exit(127);
  }

  ::close(out_devnull);
  ::close(err_pipe[1]);

  ChildResult result;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  bool pipe_open = true;
  bool reaped = false;
  int status = 0;

  while (pipe_open || !reaped) {
    if (!reaped) {
      const pid_t got = ::waitpid(pid, &status, WNOHANG);
      if (got == pid)
        reaped = true;
    }
    if (pipe_open) {
      const auto now = std::chrono::steady_clock::now();
      int wait_ms = 20;
      if (now >= deadline) {
        wait_ms = 0;
      } else {
        const auto rem =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        wait_ms = static_cast<int>(std::min<long long>(20, rem));
      }
      pollfd pfd{.fd = err_pipe[0], .events = POLLIN, .revents = 0};
      if (::poll(&pfd, 1, wait_ms) > 0) {
        char buf[1024];
        const ssize_t n = ::read(err_pipe[0], buf, sizeof buf);
        if (n > 0)
          result.stderr_text.append(buf, static_cast<std::size_t>(n));
        else
          pipe_open = false;
      } else if (reaped) {
        // Drain anything already buffered before closing.
        pollfd drain{.fd = err_pipe[0], .events = POLLIN, .revents = 0};
        if (::poll(&drain, 1, 0) <= 0)
          pipe_open = false;
      }
    }
    if (!reaped && std::chrono::steady_clock::now() >= deadline) {
      result.timed_out = true;
      (void)::kill(pid, SIGKILL);
      (void)::waitpid(pid, &status, 0);
      break;
    }
  }
  ::close(err_pipe[0]);

  if (!result.timed_out) {
    if (WIFEXITED(status)) {
      result.exited = true;
      result.exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
      result.term_signal = WTERMSIG(status);
    }
  }
  return result;
}

/// @brief Options describing expected behavior during point-by-point exhaustion.
struct ExhaustSpec {
  std::string label;
  std::string kind;
  std::string trap_code = "RT0003";
  bool allow_ok = false;
  bool test_partial = false;
  std::uint64_t max_points = 120;
  std::vector<std::pair<std::string, std::string>> extra_env;
};

/// @brief Asserts that one fault-injected execution ended safely (handled `Err` or expected trap).
/// @param spec Test specification.
/// @param mode Fault mode label (`once`, `persist`, or `partial`).
/// @param point 1-based injected failure index.
/// @param total Total observed requests for the program.
/// @param res Observed child outcome.
/// @param saw_trap Incremented when the expected runtime trap was observed.
/// @return True when the outcome is valid, false after reporting a failure.
bool check_fault_outcome(const ExhaustSpec& spec, std::string_view mode, std::uint64_t point,
                         std::uint64_t total, const ChildResult& res, std::uint64_t& saw_trap) {
  INFO("program=" << spec.label << " kind=" << spec.kind << " mode=" << mode << " N=" << point
                  << "/" << total << " exited=" << res.exited << " code=" << res.exit_code
                  << " sig=" << res.term_signal << " timed_out=" << res.timed_out << "\nstderr:\n"
                  << res.stderr_text);
  CHECK_FALSE(res.timed_out);
  CHECK_FALSE(res.stderr_text.contains("ERROR: AddressSanitizer"));
  CHECK_FALSE(res.stderr_text.contains("ERROR: LeakSanitizer"));
  CHECK_FALSE(res.stderr_text.contains("runtime error:"));
  CHECK_FALSE(res.stderr_text.contains("terminate called"));
  if (res.timed_out || res.stderr_text.contains("ERROR: AddressSanitizer") ||
      res.stderr_text.contains("ERROR: LeakSanitizer") ||
      res.stderr_text.contains("runtime error:") || res.stderr_text.contains("terminate called"))
    return false;

  if (res.exited && res.exit_code == 0) {
    // Graceful degradation (e.g. optional sigaltstack or initial region pre-alloc under once-mode)
    // or handled Err(...) in allow_ok programs is valid.
    const bool ok_allowed = spec.allow_ok || mode == "once";
    CHECK(ok_allowed);
    return ok_allowed;
  }
  const std::string expected = "panic[" + spec.trap_code + "]:";
  const bool has_trap = res.stderr_text.contains(expected);
  const bool clean_abort = res.term_signal == SIGABRT;
  CHECK(has_trap);
  CHECK(clean_abort);
  if (has_trap && clean_abort)
    ++saw_trap;
  return has_trap && clean_abort;
}

/// @brief Counts requests of `spec.kind` and replays failing every point `1..total`.
/// @param exe Compiled executable.
/// @param cwd Working directory.
/// @param spec Exhaustion specification.
void exhaust_fault_kind(const fs::path& exe, const fs::path& cwd, const ExhaustSpec& spec) {
  const fs::path count_file = cwd / "fault_count.txt";
  {
    std::vector<std::pair<std::string, std::string>> env = spec.extra_env;
    env.emplace_back("SLANG_FAULT_KIND", spec.kind);
    env.emplace_back("SLANG_FAULT_AT", "0");
    env.emplace_back("SLANG_FAULT_COUNT_FILE", count_file.string());
    const ChildResult baseline = run_child(exe, cwd, env);
    INFO("baseline program=" << spec.label << " kind=" << spec.kind << " stderr:\n"
                             << baseline.stderr_text);
    CHECK_FALSE(baseline.timed_out);
    CHECK(baseline.exited);
    CHECK(baseline.exit_code == 0);
    if (baseline.timed_out || !baseline.exited || baseline.exit_code != 0)
      return;
  }

  std::uint64_t total = 0;
  {
    std::ifstream in(count_file);
    const bool read_ok = static_cast<bool>(in >> total);
    CHECK(read_ok);
    if (!read_ok)
      return;
  }
  INFO("program=" << spec.label << " kind=" << spec.kind << " total=" << total);
  CHECK(total > 0);
  if (total == 0)
    return;
  const std::uint64_t limit = std::min(total, spec.max_points);

  std::uint64_t saw_trap = 0;
  for (const char* const mode : {"once", "persist"}) {
    for (std::uint64_t n = 1; n <= limit; ++n) {
      std::vector<std::pair<std::string, std::string>> env = spec.extra_env;
      env.emplace_back("SLANG_FAULT_KIND", spec.kind);
      env.emplace_back("SLANG_FAULT_AT", std::to_string(n));
      env.emplace_back("SLANG_FAULT_MODE", mode);
      if (!check_fault_outcome(spec, mode, n, total, run_child(exe, cwd, env), saw_trap))
        return;
    }
  }

  if (spec.test_partial) {
    for (std::uint64_t n = 1; n <= limit; ++n) {
      std::vector<std::pair<std::string, std::string>> env = spec.extra_env;
      env.emplace_back("SLANG_FAULT_KIND", spec.kind);
      env.emplace_back("SLANG_FAULT_AT", std::to_string(n));
      env.emplace_back("SLANG_FAULT_MODE", "persist");
      env.emplace_back("SLANG_FAULT_PARTIAL", "1");
      if (!check_fault_outcome(spec, "partial", n, total, run_child(exe, cwd, env), saw_trap))
        return;
    }
  }

  if (!spec.allow_ok)
    CHECK(saw_trap > 0);
}

} // namespace

TEST_CASE("Memory exhaustion traps cleanly at every allocation point", "[runtime][limits]") {
  // Exercise String growth, formatting, Vec, HashMap, and Box/Any.
  {
    const TempDir dir("slang_fault_mem_collections");
    const fs::path exe = build_fault_program(dir.path, R"SL(import std.collections;
fun main() {
    var s = String("hello");
    s.extend(", ", "world", "!");
    const formatted = f"{s} #{42}";
    var v = collections.Vec![String]();
    for i <- 0..8 { v.push(f"item-{i}"); }
    var m = collections.HashMap![String, i64]();
    for i <- 0..8 { _ = m.insert(f"k-{i}", i); }
    _ = formatted.len() + v.len() + m.len();
})SL",
                                             true);
    exhaust_fault_kind(exe, dir.path,
                       ExhaustSpec{.label = "collections",
                                   .kind = "memory",
                                   .trap_code = "RT0003",
                                   .allow_ok = false,
                                   .test_partial = false,
                                   .max_points = 120,
                                   .extra_env = {}});
  }

  // Exercise Region slabs + descriptors + deferred drops (non-ASan exercises slab pool & mmap).
  {
    const TempDir dir("slang_fault_mem_region");
    const fs::path exe = build_fault_program(dir.path, R"SL(import std.collections;
struct Tracked {
    n: i64;
    fun drop(self: *mut Self) { self.n = 0; }
}
fun main() {
    region r {
        var s = String@(region: r)("regional ");
        s.extend("allocation ", "test");
        var v = collections.Vec![Tracked]@(region: r)();
        for i <- 0..8 { v.push(Tracked.{ n: i }); }
        _ = s.len() + v.len();
    }
})SL",
                                             false);
    exhaust_fault_kind(exe, dir.path,
                       ExhaustSpec{.label = "region_slabs",
                                   .kind = "memory",
                                   .trap_code = "RT0003",
                                   .allow_ok = false,
                                   .test_partial = false,
                                   .max_points = 120,
                                   .extra_env = {}});
  }

  // Exercise Region heap blocks under ASan.
  {
    const TempDir dir("slang_fault_mem_region_asan");
    const fs::path exe = build_fault_program(dir.path, R"SL(import std.collections;
fun main() {
    region r {
        var v = collections.Vec![i64]@(region: r)();
        for i <- 0..16 { v.push(i); }
        _ = v.len();
    }
})SL",
                                             true);
    exhaust_fault_kind(exe, dir.path,
                       ExhaustSpec{.label = "region_asan",
                                   .kind = "memory",
                                   .trap_code = "RT0003",
                                   .allow_ok = false,
                                   .test_partial = false,
                                   .max_points = 120,
                                   .extra_env = {}});
  }

  // Exercise coroutines, channels, and Mutex.
  {
    const TempDir dir("slang_fault_mem_coro");
    const fs::path exe = build_fault_program(dir.path, R"SL(import std.sync;
fun worker(ch: Chan![i64], m: sync.Arc![sync.Mutex![i64]]) {
    const v = <- ch;
    var g = m.lock();
    g.* += v;
}
fun main() {
    const ch = Chan![i64](cap: 2);
    const m = sync.Arc(sync.Mutex(0));
    const t1 = cor worker(ch, m.dup());
    const t2 = cor worker(ch, m.dup());
    ch <- 10;
    ch <- 20;
    wait t1;
    wait t2;
    _ = m.lock().*;
})SL",
                                             true);
    exhaust_fault_kind(exe, dir.path,
                       ExhaustSpec{.label = "coro_chan_mutex",
                                   .kind = "memory",
                                   .trap_code = "RT0003",
                                   .allow_ok = false,
                                   .test_partial = false,
                                   .max_points = 120,
                                   .extra_env = {}});
  }

  // Exercise BigInt, BigRat, BigFloat (global C++ operator new inside lib/bigint/).
  {
    const TempDir dir("slang_fault_mem_bignum");
    const fs::path exe = build_fault_program(dir.path, R"SL(fun main() {
    var a: bigint = (1 as bigint) << (256 as bigint);
    var b: bigint = a * a + (123456789 as bigint);
    var q: bigrat = (b as bigrat) / (7 as bigrat);
    var f: bigfloat = (b as bigfloat) + (3.14159 as bigfloat);
    _ = f"done {a > 0} {q > 0} {f > 0}";
})SL",
                                             true);
    exhaust_fault_kind(exe, dir.path,
                       ExhaustSpec{.label = "bignum",
                                   .kind = "memory",
                                   .trap_code = "RT0003",
                                   .allow_ok = false,
                                   .test_partial = false,
                                   .max_points = 120,
                                   .extra_env = {}});
  }
}

TEST_CASE("Thread creation failure traps cleanly with RT0003", "[runtime][limits]") {
  const TempDir dir("slang_fault_thread");
  const fs::path exe = build_fault_program(dir.path, R"SL(import std.fs;
fun touch(i: i64) {
    match fs.File.create(f"t{i}.tmp" as str) {
        Ok(f) => { var file = move f; _ = file.write_str("ok"); },
        Err(_) => {},
    }
}
fun main() {
    const a = cor touch(1);
    const b = cor touch(2);
    wait a;
    wait b;
})SL",
                                           true);
  exhaust_fault_kind(exe, dir.path,
                     ExhaustSpec{.label = "thread_spawn",
                                 .kind = "thread",
                                 .trap_code = "RT0003",
                                 .allow_ok = false,
                                 .test_partial = false,
                                 .max_points = 120,
                                 .extra_env = {{"SLANG_WORKERS", "2"}}});
}

TEST_CASE("File descriptor exhaustion returns Err or traps cleanly", "[runtime][limits]") {
  const TempDir dir("slang_fault_fd");
  const fs::path exe = build_fault_program(dir.path, R"SL(import std.fs;
import std.process;
fun main() {
    match fs.File.create("sample.txt") {
        Ok(f) => {
            var file = move f;
            _ = file.write_str("hello");
        },
        Err(_) => {},
    }
    match fs.File.open("sample.txt") {
        Ok(f) => {
            var file = move f;
            var buf = [0 as u8; 16];
            _ = file.read(buf[..]);
        },
        Err(_) => {},
    }
    match process.start(["true"]) {
        Ok(child) => {
            var c = move child;
            match c.wait() {
                Ok(_) => {},
                Err(_) => { process.exit(2); },
            }
        },
        Err(_) => {},
    }
    _ = process.run(["true"]);
})SL",
                                           true);
  exhaust_fault_kind(exe, dir.path,
                     ExhaustSpec{.label = "fd_exhaust",
                                 .kind = "fd",
                                 .trap_code = "RT0003",
                                 .allow_ok = true,
                                 .test_partial = false,
                                 .max_points = 120,
                                 .extra_env = {}});
}

TEST_CASE("Process spawn failure returns Err cleanly without leaks", "[runtime][limits]") {
  const TempDir dir("slang_fault_process");
  const fs::path exe = build_fault_program(dir.path, R"SL(import std.process;
fun main() -> i32 {
    match process.start(["true"]) {
        Ok(child) => {
            var c = move child;
            match c.wait() {
                Ok(_) => {},
                Err(_) => { return 2; },
            }
        },
        Err(_) => {},
    }
    match process.run(["true"]) {
        Ok(out) => {
            if not out.status.is_success() { return 3; }
        },
        Err(_) => {},
    }
    return 0;
})SL",
                                           true);
  exhaust_fault_kind(exe, dir.path,
                     ExhaustSpec{.label = "process_spawn",
                                 .kind = "process",
                                 .trap_code = "RT0003",
                                 .allow_ok = true,
                                 .test_partial = false,
                                 .max_points = 120,
                                 .extra_env = {}});
}

TEST_CASE("Write and partial-write failures report Err on files and RT0018 on stdout",
          "[runtime][limits]") {
  // File writes (including mid-write partial write followed by ENOSPC) return Err cleanly.
  {
    const TempDir dir("slang_fault_write_file");
    const fs::path exe = build_fault_program(dir.path, R"SL(import std.fs;
fun main() {
    match fs.File.create("out.dat") {
        Ok(f) => {
            var file = move f;
            _ = file.write_str("0123456789abcdef0123456789abcdef");
            _ = file.write_all(b"more bytes written after partial");
            _ = file.truncate(8);
        },
        Err(_) => {},
    }
})SL",
                                             true);
    exhaust_fault_kind(exe, dir.path,
                       ExhaustSpec{.label = "file_write",
                                   .kind = "write",
                                   .trap_code = "RT0003",
                                   .allow_ok = true,
                                   .test_partial = true,
                                   .max_points = 120,
                                   .extra_env = {}});
  }

  // Stdout writes failing with ENOSPC trap cleanly with RT0018.
  {
    const TempDir dir("slang_fault_write_stdout");
    const fs::path exe = build_fault_program(dir.path, R"SL(fun main() {
    println("first line of output");
    println("second line of output");
})SL",
                                             true);
    exhaust_fault_kind(exe, dir.path,
                       ExhaustSpec{.label = "stdout_write",
                                   .kind = "write",
                                   .trap_code = "RT0018",
                                   .allow_ok = false,
                                   .test_partial = true,
                                   .max_points = 120,
                                   .extra_env = {}});
  }
}

TEST_CASE("Real OS setrlimit bounds are handled cleanly", "[runtime][limits]") {
  // RLIMIT_NOFILE: opening files past the limit returns Err and never crashes or leaks.
  {
    const TempDir dir("slang_rlimit_nofile");
    const fs::path exe = build_fault_program(dir.path, R"SL(import std.collections;
import std.fs;
fun main() -> i32 {
    var files = collections.Vec![fs.File]();
    var saw_err = false;
    for i <- 0..64 {
        match fs.File.create(f"f{i}.tmp" as str) {
            Ok(f) => files.push(move f),
            Err(_) => {
                saw_err = true;
                break;
            },
        }
    }
    return if saw_err { yield 0; } else { yield 1; };
})SL",
                                             true);
    const ChildResult res = run_child(exe, dir.path, {}, [] {
      struct rlimit rl{};
      if (::getrlimit(RLIMIT_NOFILE, &rl) == 0) {
        rl.rlim_cur = std::min<rlim_t>(rl.rlim_max, 24);
        (void)::setrlimit(RLIMIT_NOFILE, &rl);
      }
    });
    INFO("rlimit_nofile stderr:\n" << res.stderr_text);
    REQUIRE(res.exited);
    REQUIRE(res.exit_code == 0);
  }

  // RLIMIT_FSIZE: writing past the file size limit returns Err(EFBIG) instead of dying on SIGXFSZ.
  {
    const TempDir dir("slang_rlimit_fsize");
    const fs::path exe = build_fault_program(dir.path, R"SL(import std.fs;
fun main() -> i32 {
    var file = match fs.File.create("small.bin") {
        Ok(f) => move f,
        Err(_) => { return 2; },
    };
    const chunk = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    for _ <- 0..16 {
        match file.write_str(chunk) {
            Ok(_) => {},
            Err(_) => { return 0; },
        }
    }
    return 1;
})SL",
                                             true);
    const ChildResult res = run_child(exe, dir.path, {}, [] {
      struct rlimit rl{};
      if (::getrlimit(RLIMIT_FSIZE, &rl) == 0) {
        rl.rlim_cur = std::min<rlim_t>(rl.rlim_max, 128);
        (void)::setrlimit(RLIMIT_FSIZE, &rl);
      }
    });
    INFO("rlimit_fsize stderr:\n" << res.stderr_text);
    REQUIRE(res.exited);
    REQUIRE(res.exit_code == 0);
  }

  // SLANG_MAX_THREADS cap traps with RT0003 when blocking calls exhaust spare threads.
  {
    const TempDir dir("slang_limit_threads");
    const fs::path fifo = dir.path / "block_fifo";
    REQUIRE(::mkfifo(fifo.c_str(), 0600) == 0);
    const fs::path exe = build_fault_program(dir.path, R"SL(import std.collections;
import std.fs;
fun open_fifo() {
    _ = fs.File.open("block_fifo");
}
fun main() {
    var tasks = collections.Vec![Task![()]]();
    for _ <- 0..4 { tasks.push(cor open_fifo()); }
    _ = Task.all(move tasks);
})SL",
                                             true);
    const ChildResult res =
        run_child(exe, dir.path, {{"SLANG_WORKERS", "1"}, {"SLANG_MAX_THREADS", "2"}});
    INFO("SLANG_MAX_THREADS stderr:\n" << res.stderr_text);
    CHECK_FALSE(res.timed_out);
    CHECK(res.term_signal == SIGABRT);
    CHECK(res.stderr_text.contains("panic[RT0003]:"));
    CHECK(res.stderr_text.contains("SLANG_MAX_THREADS"));
  }
}
