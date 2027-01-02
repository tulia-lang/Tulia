/// @file
/// @brief Tests for REPL background tasks, deadlock-safe IPC, Ctrl-C, `@tasks`, `@cancel`, and
///        clean exit under `ExitWait`.

#include "tulia/driver/repl.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace {

/// @brief Evaluates @p line and asserts exit code 0, reporting captured streams on failure.
void eval_ok(tulia::driver::ReplSession& repl, std::string_view line, std::ostringstream& out,
             std::ostringstream& err) {
  const int rc = repl.eval_line(line, out, err);
  INFO("line: " << line);
  INFO("out: " << out.str());
  INFO("err: " << err.str());
  REQUIRE(rc == 0);
}

/// @brief RAII non-blocking pipe for deterministic Ctrl-C (`SIGINT`) injection in tests.
struct InterruptPipe {
  int read_fd = -1;
  int write_fd = -1;

  InterruptPipe() {
    int fds[2]{-1, -1};
    REQUIRE(::pipe(fds) == 0);
    read_fd = fds[0];
    write_fd = fds[1];
    const int fl = ::fcntl(read_fd, F_GETFL);
    if (fl >= 0)
      (void)::fcntl(read_fd, F_SETFL, fl | O_NONBLOCK);
  }

  ~InterruptPipe() {
    if (read_fd >= 0)
      ::close(read_fd);
    if (write_fd >= 0)
      ::close(write_fd);
  }

  InterruptPipe(const InterruptPipe&) = delete;
  InterruptPipe& operator=(const InterruptPipe&) = delete;

  void send_ctrl_c() const {
    const char b = 1;
    REQUIRE(::write(write_fd, &b, 1) == 1);
  }
};

/// @brief Output stream buffer that sets an atomic flag as soon as @p needle is written.
class TriggerBuf final : public std::stringbuf {
public:
  TriggerBuf(std::string needle, std::atomic<bool>& flag)
      : needle_(std::move(needle)), flag_(flag) {}

protected:
  std::streamsize xsputn(const char* s, std::streamsize n) override {
    const std::streamsize res = std::stringbuf::xsputn(s, n);
    if (!flag_.load(std::memory_order_relaxed) && str().contains(needle_))
      flag_.store(true, std::memory_order_release);
    return res;
  }

  int sync() override {
    if (!flag_.load(std::memory_order_relaxed) && str().contains(needle_))
      flag_.store(true, std::memory_order_release);
    return std::stringbuf::sync();
  }

private:
  std::string needle_;
  std::atomic<bool>& flag_;
};

} // namespace

TEST_CASE("REPL runs background tasks, channels, and select across lines", "[repl][tasks]") {
  tulia::driver::ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  eval_ok(repl, "import \"std/time\";", out, err);
  eval_ok(repl, "fun compute(n: i64) -> i64 { time.sleep(time.millis(30)); return n * 2; }", out,
          err);
  eval_ok(repl, "const t = cor compute(21);", out, err);

  // Other lines run immediately while `t` works in the background.
  out.str("");
  eval_ok(repl, "1 + 2", out, err);
  CHECK(out.str() == "3 : i64\n");

  // `wait t` collects the result on a later line.
  out.str("");
  eval_ok(repl, "wait t", out, err);
  CHECK(out.str() == "42 : i64\n");

  // Channel communication across multiple lines.
  eval_ok(repl, "const ch = Chan![i64](cap: 2);", out, err);
  eval_ok(repl, "fun sender(c: Chan![i64]) { c <- 10; c <- 20; }", out, err);
  eval_ok(repl, "const st = cor sender(ch.dup());", out, err);
  out.str("");
  eval_ok(repl, "<-ch", out, err);
  CHECK(out.str() == "10 : i64\n");

  // `select` across lines.
  eval_ok(repl, "const ch2 = Chan![i64](cap: 1);", out, err);
  out.str("");
  eval_ok(repl, "select { const v <- ch { println(v); } const v <- ch2 { println(v); } }", out,
          err);
  CHECK(out.str() == "20\n");
  eval_ok(repl, "wait st;", out, err);

  // Background task printing asynchronously while at the prompt.
  eval_ok(repl, "fun noisy() { time.sleep(time.millis(20)); println(\"ASYNC_HELLO\"); }", out, err);
  eval_ok(repl, "const nt = cor noisy();", out, err);
  out.str("");
  for (int i = 0; i < 40; ++i) {
    repl.drain_background_output(out, err);
    if (out.str().contains("ASYNC_HELLO"))
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  CHECK(out.str().contains("ASYNC_HELLO"));
  eval_ok(repl, "wait nt;", out, err);
}

TEST_CASE("REPL detects deadlocked lines with RT0026 and stays quiet at prompt", "[repl][tasks]") {
  tulia::driver::ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  eval_ok(repl, "import \"std/time\";", out, err);

  // Waiting at the prompt with a sleeping background task must NOT trigger false RT0026/RT0027.
  eval_ok(repl, "fun nap() { time.sleep(time.seconds(60)); }", out, err);
  eval_ok(repl, "const bg = cor nap();", out, err);
  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  out.str("");
  err.str("");
  repl.drain_background_output(out, err);
  CHECK(err.str().empty());
  eval_ok(repl, "1 + 1", out, err);
  CHECK(out.str() == "2 : i64\n");

  // Deadlock inside a running line MUST still trigger RT0026 even with the control thread alive.
  out.str("");
  err.str("");
  eval_ok(repl, "@reset;", out, err);
  eval_ok(repl, "const ch = Chan![i64]();", out, err);
  out.str("");
  err.str("");
  CHECK(repl.eval_line("<-ch", out, err) == 1);
  CHECK(err.str().contains("RT0026"));
  CHECK(err.str().contains("restarting"));

  // Session is alive and usable after deadlock recovery.
  out.str("");
  err.str("");
  eval_ok(repl, "7 * 6", out, err);
  CHECK(out.str() == "42 : i64\n");
}

TEST_CASE("REPL @tasks and @cancel inspect and control live tasks", "[repl][tasks]") {
  tulia::driver::ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  // 0 tasks before spawning any.
  eval_ok(repl, "@tasks", out, err);
  CHECK(out.str().contains("no running tasks"));

  eval_ok(repl, "import \"std/time\";", out, err);
  eval_ok(repl, "fun wait_forever(c: Chan![i64]) -> i64 { return <-c; }", out, err);
  eval_ok(repl, "const gate = Chan![i64]();", out, err);
  eval_ok(repl, "const t = cor wait_forever(gate.dup());", out, err);

  // Give the task a moment to suspend on the channel.
  std::this_thread::sleep_for(std::chrono::milliseconds(30));

  out.str("");
  err.str("");
  eval_ok(repl, "@tasks", out, err);
  CHECK(out.str().contains("#1"));
  CHECK(out.str().contains("wait_forever"));
  CHECK(out.str().contains("waiting"));
  CHECK(out.str().contains("channel recv"));
  CHECK(out.str().contains("since "));

  // Inspect task #1 in detail.
  out.str("");
  err.str("");
  eval_ok(repl, "@tasks 1", out, err);
  CHECK(out.str().contains("#1"));
  CHECK(out.str().contains("wait_forever"));
  CHECK(out.str().contains("waiting for"));

  // Unknown task ID reports an error.
  out.str("");
  err.str("");
  CHECK(repl.eval_line("@tasks 9999", out, err) == 1);
  CHECK(err.str().contains("not running"));

  // Cancel task #1; `wait t` sees cancellation cleanly.
  out.str("");
  err.str("");
  eval_ok(repl, "@cancel 1", out, err);
  CHECK(out.str().contains("cancelled task #1"));

  // Wait for task #1 to finish cancellation, then `@tasks` shows none.
  for (int i = 0; i < 40; ++i) {
    out.str("");
    err.str("");
    eval_ok(repl, "@tasks", out, err);
    if (out.str().contains("no running tasks"))
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  CHECK(out.str().contains("no running tasks"));

  // Cancelling an already-finished task reports an error.
  out.str("");
  err.str("");
  CHECK(repl.eval_line("@cancel 1", out, err) == 1);
  CHECK(err.str().contains("not running"));

  // Stress: 1,000 concurrent tasks with pagination above 50 and concurrent completions.
  eval_ok(repl, "fun short_wait(c: Chan![i64]) { for _ <- c { break; } }", out, err);
  eval_ok(repl, "const barrier = Chan![i64]();", out, err);
  eval_ok(repl, "for _ <- 0..1000 { cor short_wait(barrier.dup()); }", out, err);
  std::this_thread::sleep_for(std::chrono::milliseconds(40));
  out.str("");
  err.str("");
  eval_ok(repl, "@tasks", out, err);
  CHECK(out.str().contains("... and "));
  CHECK(out.str().contains("total)"));

  // Close barrier so all 1,000 tasks finish cleanly.
  eval_ok(repl, "barrier.close();", out, err);
  for (int i = 0; i < 100; ++i) {
    out.str("");
    err.str("");
    eval_ok(repl, "@tasks", out, err);
    if (out.str().contains("no running tasks"))
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  CHECK(out.str().contains("no running tasks"));
}

TEST_CASE("REPL Ctrl-C cancels running line without killing background tasks, and double Ctrl-C "
          "restarts non-yielding lines",
          "[repl][tasks]") {
  tulia::driver::ReplSession repl;
  InterruptPipe sig_pipe;
  repl.set_interrupt_fd(sig_pipe.read_fd);

  std::ostringstream out;
  std::ostringstream err;

  eval_ok(repl, "import \"std/time\";", out, err);
  eval_ok(repl, "fun bg_job(c: Chan![i64]) -> i64 { return <-c; }", out, err);
  eval_ok(repl, "const bg_ch = Chan![i64](cap: 1);", out, err);
  eval_ok(repl, "const bg = cor bg_job(bg_ch.dup());", out, err);

  // Single Ctrl-C cancels a waiting line while keeping `bg` alive.
  const pid_t pid_before = repl.session_pid();
  std::atomic<bool> sleep_started{false};
  std::atomic<bool> sleep_done{false};
  TriggerBuf wait_buf("SLEEP_READY", sleep_started);
  std::ostream wait_out(&wait_buf);
  std::thread sender([&] {
    // Wait until the line actually begins executing (or finishes) so heavy sanitizer builds do not
    // deliver Ctrl-C prematurely before `main_task` starts.
    for (int i = 0; i < 3000 && !sleep_started.load(std::memory_order_acquire) &&
                    !sleep_done.load(std::memory_order_acquire);
         ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (sleep_done.load(std::memory_order_acquire))
      return;
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    sig_pipe.send_ctrl_c();
  });
  err.str("");
  CHECK(repl.eval_line("println(\"SLEEP_READY\"); time.sleep(time.seconds(30));", wait_out, err) ==
        1);
  sleep_done.store(true, std::memory_order_release);
  sender.join();
  CHECK(err.str().contains("interrupted"));
  CHECK(repl.session_pid() == pid_before);

  // Background task from the earlier line is still alive and produces its result.
  eval_ok(repl, "bg_ch <- 99;", out, err);
  out.str("");
  err.str("");
  eval_ok(repl, "wait bg", out, err);
  CHECK(out.str() == "99 : i64\n");

  // Non-yielding blocking C call: first Ctrl-C warns after ~200 ms, second Ctrl-C restarts cleanly.
  eval_ok(repl, "extern \"C\" fun sleep(secs: u32) -> u32;", out, err);
  eval_ok(repl, "@[unsafe] fun block_c() { println(\"BLOCK_READY\"); _ = sleep(10 as u32); }", out,
          err);
  eval_ok(repl, "fun helper() -> i64 { return 77; }", out, err);
  eval_ok(repl, "var keep_me = 123;", out, err);

  std::atomic<bool> block_started{false};
  std::atomic<bool> warn_seen{false};
  std::atomic<bool> block_done{false};
  TriggerBuf block_buf("BLOCK_READY", block_started);
  std::ostream block_out(&block_buf);
  TriggerBuf warn_buf("not yielding to cancel", warn_seen);
  std::ostream warn_err(&warn_buf);
  std::thread double_ctrl_c([&] {
    for (int i = 0; i < 3000 && !block_started.load(std::memory_order_acquire) &&
                    !block_done.load(std::memory_order_acquire);
         ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (block_done.load(std::memory_order_acquire))
      return;
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    sig_pipe.send_ctrl_c();
    // Wait until the non-yielding warning is actually emitted before sending the second Ctrl-C,
    // so heavy CPU load cannot collapse both interrupts into a rapid kill that skips the warning.
    for (int i = 0; i < 3000 && !warn_seen.load(std::memory_order_acquire) &&
                    !block_done.load(std::memory_order_acquire);
         ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (!block_done.load(std::memory_order_acquire))
      sig_pipe.send_ctrl_c();
  });
  CHECK(repl.eval_line("block_c()", block_out, warn_err) == 1);
  block_done.store(true, std::memory_order_release);
  double_ctrl_c.join();
  INFO("block_out: " << block_buf.str());
  INFO("block_err: " << warn_buf.str());
  CHECK(warn_buf.str().contains("not yielding to cancel"));
  CHECK(warn_buf.str().contains("session interrupted; restarting"));
  CHECK(warn_buf.str().contains("cleared variables:"));
  CHECK(warn_buf.str().contains("keep_me"));
  CHECK(repl.session_pid() != pid_before);

  // Definitions survive the forced restart.
  out.str("");
  err.str("");
  eval_ok(repl, "helper()", out, err);
  CHECK(out.str() == "77 : i64\n");
}

TEST_CASE("REPL attributes background task traps and restarts cleanly", "[repl][tasks]") {
  tulia::driver::ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  eval_ok(repl, "import \"std/time\";", out, err);
  eval_ok(repl, "fun boom_bg() { time.sleep(time.millis(30)); panic(\"bg crash\"); }", out, err);
  eval_ok(repl, "var survivor = 5;", out, err);
  eval_ok(repl, "cor boom_bg();", out, err);

  // Poll until the background task traps and triggers clean restart.
  out.str("");
  err.str("");
  for (int i = 0; i < 60; ++i) {
    repl.drain_background_output(out, err);
    if (err.str().contains("restarting"))
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  CHECK(err.str().contains("bg crash"));
  CHECK(err.str().contains("in background task #"));
  CHECK(err.str().contains("boom_bg"));
  CHECK(err.str().contains("restarting"));
  CHECK(err.str().contains("survivor"));

  // Fresh session works immediately.
  out.str("");
  err.str("");
  eval_ok(repl, "10 + 5", out, err);
  CHECK(out.str() == "15 : i64\n");
}

TEST_CASE("REPL clean exit cancels handle-held background Task under ExitWait", "[repl][tasks]") {
  tulia::driver::ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  eval_ok(repl, "import \"std/time\";", out, err);
  eval_ok(repl, "import \"std/process\";", out, err);
  eval_ok(repl, "extern \"C\" fun sleep(secs: u32) -> u32;", out, err);
  eval_ok(repl, "process.set_exit_wait(limit: time.millis(250));", out, err);
  eval_ok(repl, "@[unsafe] fun stuck_bg() { _ = sleep(10 as u32); }", out, err);
  eval_ok(repl, "const h = cor stuck_bg();", out, err);
  std::this_thread::sleep_for(std::chrono::milliseconds(30));

  out.str("");
  err.str("");
  const auto t0 = std::chrono::steady_clock::now();
  CHECK(repl.eval_line("@quit", out, err) == -1);
  const auto elapsed_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
          .count();
  INFO("out: " << out.str());
  INFO("err: " << err.str());
  CHECK(elapsed_ms < 5000);
  CHECK(out.str().contains("cancelled background tasks:"));
  CHECK(out.str().contains("stuck_bg"));
  CHECK(out.str().contains("did not stop after"));
}
