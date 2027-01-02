/// @file
/// @brief Unit, snapshot, history concurrency, save/load, and PTY integration tests for the
///        full-screen REPL.

#include "repl_commands.hpp"
#include "repl_editor.hpp"
#include "repl_history.hpp"
#include "repl_term.hpp"
#include "repl_tui.hpp"

#include "tulia/driver/repl.hpp"
#include "tulia/support/terminal.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <set>
#include <sstream>
#include <string>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

using namespace tulia::driver;
using namespace tulia::driver::repl;
using namespace tulia::support;

struct TempDir {
  fs::path path;

  explicit TempDir(std::string_view tag) {
    const auto base = fs::temp_directory_path();
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = base / ("tulia_repl_screen_" + std::string(tag) + "_" + std::to_string(::getpid()) +
                   "_" + std::to_string(stamp));
    fs::create_directories(path);
  }

  ~TempDir() {
    std::error_code ec;
    fs::permissions(path, fs::perms::owner_all, ec);
    fs::remove_all(path, ec);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
};

std::string read_file_str(const fs::path& p) {
  std::ifstream ifs(p);
  return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

/// @brief Minimal POSIX PTY harness for end-to-end tests of `tulia repl`.
struct PtyProcess {
  int master_fd = -1;
  pid_t pid = -1;
  std::optional<int> reaped_status;
  std::string rx_buf;

  ~PtyProcess() {
    if (master_fd >= 0)
      ::close(master_fd);
    if (pid > 0) {
      int st = 0;
      if (::waitpid(pid, &st, WNOHANG) == 0) {
        (void)::kill(pid, SIGKILL);
        while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
      }
    }
  }

  PtyProcess() = default;
  PtyProcess(const PtyProcess&) = delete;
  PtyProcess& operator=(const PtyProcess&) = delete;

  bool spawn(const std::vector<std::string>& args, const std::vector<std::string>& env_overrides,
             int cols, int rows) {
    master_fd = ::posix_openpt(O_RDWR | O_NOCTTY);
    if (master_fd < 0)
      return false;
    if (::grantpt(master_fd) != 0 || ::unlockpt(master_fd) != 0)
      return false;
    const char* slave_name = ::ptsname(master_fd);
    if (slave_name == nullptr)
      return false;

    struct winsize ws{};
    ws.ws_col = static_cast<unsigned short>(cols);
    ws.ws_row = static_cast<unsigned short>(rows);
    (void)::ioctl(master_fd, TIOCSWINSZ, &ws);

    const std::string slave_path(slave_name);
    pid = ::fork();
    if (pid < 0)
      return false;
    if (pid == 0) {
      ::close(master_fd);
      (void)::setsid();
      const int slave_fd = ::open(slave_path.c_str(), O_RDWR);
      if (slave_fd < 0)
        _exit(127);
      (void)::ioctl(slave_fd, TIOCSCTTY, 0);
      (void)::ioctl(slave_fd, TIOCSWINSZ, &ws);
      (void)::dup2(slave_fd, STDIN_FILENO);
      (void)::dup2(slave_fd, STDOUT_FILENO);
      (void)::dup2(slave_fd, STDERR_FILENO);
      if (slave_fd > STDERR_FILENO)
        ::close(slave_fd);

      for (const std::string& kv : env_overrides) {
        const auto eq = kv.find('=');
        if (eq == std::string::npos)
          (void)::unsetenv(kv.c_str());
        else
          (void)::setenv(kv.substr(0, eq).c_str(), kv.substr(eq + 1).c_str(), 1);
      }

      std::vector<char*> argv;
      argv.reserve(args.size() + 1);
      for (const std::string& a : args)
        argv.push_back(const_cast<char*>(a.c_str()));
      argv.push_back(nullptr);
      ::execv(argv[0], argv.data());
      _exit(127);
    }

    const int fl = ::fcntl(master_fd, F_GETFL);
    if (fl >= 0)
      (void)::fcntl(master_fd, F_SETFL, fl | O_NONBLOCK);
    return true;
  }

  void send(std::string_view data) const {
    const char* ptr = data.data();
    std::size_t rem = data.size();
    while (rem > 0) {
      const ssize_t n = ::write(master_fd, ptr, rem);
      if (n > 0) {
        ptr += n;
        rem -= static_cast<std::size_t>(n);
      } else if (n < 0 && (errno == EINTR || errno == EAGAIN)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      } else {
        break;
      }
    }
  }

  std::string read_until(std::string_view needle, int timeout_ms = 8000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    char buf[4096];
    while (std::chrono::steady_clock::now() < deadline) {
      if (!needle.empty()) {
        const auto pos = rx_buf.find(needle);
        if (pos != std::string::npos) {
          const std::size_t cut = pos + needle.size();
          std::string out = rx_buf.substr(0, cut);
          rx_buf.erase(0, cut);
          return out;
        }
      }
      struct pollfd pfd{.fd = master_fd, .events = POLLIN, .revents = 0};
      const int pr = ::poll(&pfd, 1, 25);
      if (pr > 0) {
        const ssize_t n = ::read(master_fd, buf, sizeof(buf));
        if (n > 0)
          rx_buf.append(buf, static_cast<std::size_t>(n));
        else if (n == 0)
          break;
        else if (errno != EINTR && errno != EAGAIN)
          break;
      }
    }
    std::string out = std::move(rx_buf);
    rx_buf.clear();
    return out;
  }

  std::string drain_remaining(int timeout_ms = 10000) {
    std::string out = std::move(rx_buf);
    rx_buf.clear();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    char buf[4096];
    while (std::chrono::steady_clock::now() < deadline) {
      if (pid > 0 && !reaped_status.has_value()) {
        int st = 0;
        if (::waitpid(pid, &st, WNOHANG) == pid) {
          reaped_status = WIFEXITED(st) ? WEXITSTATUS(st) : -WTERMSIG(st);
          pid = -1;
        }
      }
      struct pollfd pfd{.fd = master_fd, .events = POLLIN, .revents = 0};
      const int pr = ::poll(&pfd, 1, 25);
      if (pr > 0) {
        const ssize_t n = ::read(master_fd, buf, sizeof(buf));
        if (n > 0) {
          out.append(buf, static_cast<std::size_t>(n));
          continue;
        }
        if (reaped_status.has_value())
          break;
      }
      if (reaped_status.has_value() && pr == 0)
        break;
    }
    return out;
  }

  void resize(int cols, int rows) const {
    struct winsize ws{};
    ws.ws_col = static_cast<unsigned short>(cols);
    ws.ws_row = static_cast<unsigned short>(rows);
    (void)::ioctl(master_fd, TIOCSWINSZ, &ws);
  }

  int wait_exit(int timeout_ms = 5000) {
    if (reaped_status.has_value())
      return *reaped_status;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    int status = 0;
    while (std::chrono::steady_clock::now() < deadline) {
      const pid_t r = ::waitpid(pid, &status, WNOHANG);
      if (r == pid) {
        pid = -1;
        reaped_status = WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
        return *reaped_status;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return -999;
  }
};

} // namespace

TEST_CASE("Terminal color and full-screen detection respects NO_COLOR, TERM=dumb, TTY, and --plain",
          "[repl][screen]") {
  CHECK(is_dumb_term("dumb"));
  CHECK_FALSE(is_dumb_term("xterm-256color"));
  CHECK_FALSE(is_dumb_term(""));

  CHECK(should_use_color(true, std::nullopt, "xterm-256color"));
  CHECK(should_use_color(true, "", "xterm-256color")); // Empty NO_COLOR is ignored per spec.
  CHECK_FALSE(should_use_color(true, "1", "xterm-256color"));
  CHECK_FALSE(should_use_color(true, std::nullopt, "dumb"));
  CHECK_FALSE(should_use_color(false, std::nullopt, "xterm-256color"));

  CHECK(should_use_fullscreen(true, true, false, "xterm-256color"));
  CHECK_FALSE(should_use_fullscreen(true, true, true, "xterm-256color")); // --plain
  CHECK_FALSE(should_use_fullscreen(true, true, false, "dumb"));          // TERM=dumb
  CHECK_FALSE(should_use_fullscreen(false, true, false, "xterm-256color"));
  CHECK_FALSE(should_use_fullscreen(true, false, false, "xterm-256color"));
}

TEST_CASE("Lexer-backed completeness handles raw strings, nested f-strings, and comments",
          "[repl][screen]") {
  // Raw strings containing braces and quotes.
  CHECK(ReplSession::is_input_complete(R"(const s = r#"{"#;)"));
  CHECK(ReplSession::is_input_complete(R"(const s = r#"line 1
line 2"#;)"));
  CHECK_FALSE(ReplSession::is_input_complete(R"(const s = r#"unclosed)"));

  // Nested format strings.
  CHECK(ReplSession::is_input_complete(R"(f"hi {"a"}")"));
  CHECK(ReplSession::is_input_complete(R"(f"hi {
  "a"
}")"));
  CHECK_FALSE(ReplSession::is_input_complete(R"(f"hi {1 + 2)"));
  CHECK_FALSE(ReplSession::is_input_complete(R"(f"hi {foo(
)"));

  // Nested block comments and line comments with braces.
  CHECK(ReplSession::is_input_complete("const x = 1; // {\n"));
  CHECK(ReplSession::is_input_complete("/* outer /* inner */ still */ 1"));
  CHECK_FALSE(ReplSession::is_input_complete("/* outer /* inner */"));

  // Delimiters including `.{` and `![`.
  CHECK_FALSE(ReplSession::is_input_complete("const p = Point.{ x: 1"));
  CHECK(ReplSession::is_input_complete("const p = Point.{ x: 1 };"));
  CHECK_FALSE(ReplSession::is_input_complete("var v: Vec![i64"));
  CHECK(ReplSession::is_input_complete("var v: Vec![i64];"));
  CHECK_FALSE(ReplSession::is_input_complete("fun f() {\n  return 1;"));
  CHECK(ReplSession::is_input_complete("fun f() {\n  return 1;\n}"));
}

TEST_CASE("ANSI output sanitizer preserves safe SGR only and neutralizes OSC 52 and CSI",
          "[repl][screen]") {
  OutputSanitizer san;

  // Safe SGR preserved when allow_color=true, stripped when allow_color=false.
  CHECK(san.sanitize("\x1b[31mred\x1b[0m", true) == "\x1b[31mred\x1b[0m");
  CHECK(san.sanitize("\x1b[31mred\x1b[0m", false) == "red");

  // CSI cursor moves & clear screen escaped visibly with zero raw ESC bytes.
  const std::string csi = san.sanitize("\x1b[2J\x1b[10;20Hhello", true);
  CHECK_FALSE(csi.contains('\x1b'));
  CHECK(csi.contains("^[[2J"));
  CHECK(csi.contains("^[[10;20H"));
  CHECK(csi.contains("hello"));

  // OSC 52 clipboard spoofing blocked (both BEL and ST terminators).
  const std::string osc_bel = san.sanitize("\x1b]52;c;aGVsbG8=\x07safe", true);
  CHECK_FALSE(osc_bel.contains('\x1b'));
  CHECK_FALSE(osc_bel.contains('\x07'));
  CHECK(osc_bel.contains("^[]52;c;"));
  CHECK(osc_bel.contains("safe"));

  const std::string osc_st = san.sanitize("\x1b]52;c;aGVsbG8=\x1b\\after", true);
  CHECK_FALSE(osc_st.contains('\x1b'));
  CHECK(osc_st.contains("after"));

  // DCS sequence blocked.
  const std::string dcs = san.sanitize("\x1bPpayload\x1b\\ok", true);
  CHECK_FALSE(dcs.contains('\x1b'));
  CHECK(dcs.contains("ok"));

  // Split escape sequence across chunks is still caught.
  const std::string part1 = san.sanitize("a\x1b]52;c;", true);
  const std::string part2 = san.sanitize("AAAA\x07"
                                         "b",
                                         true);
  CHECK_FALSE(part1.contains('\x1b'));
  CHECK_FALSE(part2.contains('\x1b'));
  CHECK(part1 + part2 == "a^[]52;c;AAAAb");

  // CRLF normalized to LF; lone CR and backspace rendered visibly.
  CHECK(san.sanitize("line1\r\nline2\rover\b", true) == "line1\nline2^Mover^H");

  // Strip SGR helper leaves plain text intact.
  CHECK(strip_sgr("\x1b[1;32m42\x1b[0m : i64") == "42 : i64");

  // Base64 & OSC 52 encoder check.
  CHECK(encode_base64("hello") == "aGVsbG8=");
  CHECK(format_osc52_copy("hello") == "\x1b]52;c;aGVsbG8=\x07");
}

TEST_CASE("Unicode display width and ReplEditor multi-line editing/undo/redo work properly",
          "[repl][screen]") {
  CHECK(display_width("abc") == 3);
  CHECK(display_width("\x1b[31mabc\x1b[0m") == 3);
  CHECK(display_width("\xe4\xb8\xad\xe6\x96\x87") == 4); // U+4E2D U+6587 (2 CJK wide chars)
  CHECK(display_width("\xf0\x9f\x9a\x80") == 2);         // rocket emoji

  ReplEditor ed;
  ed.insert_text("hello");
  ed.insert_text(" ");
  ed.insert_text("world");
  CHECK(ed.text() == "hello world");

  ed.move_word_left();
  CHECK(ed.cursor() == 6);
  ed.insert_paste("my\nnew ");
  CHECK(ed.text() == "hello my\nnew world");
  CHECK(ed.lines().size() == 2);

  // Undo paste restores exact previous state, redo restores paste.
  CHECK(ed.undo());
  CHECK(ed.text() == "hello world");
  CHECK(ed.redo());
  CHECK(ed.text() == "hello my\nnew world");

  // Mouse click placement respects wide CJK characters.
  ed.clear();
  ed.insert_text("\xe4\xb8\xad\xe6\x96\x87x"); // U+4E2D U+6587 'x' -> cols 0..1, 2..3, 4
  ed.set_cursor_line_col(0, 2);
  CHECK(ed.cursor() == 3); // Right after U+4E2D (3 bytes).
  ed.set_cursor_line_col(0, 4);
  CHECK(ed.cursor() == 6); // Right before "x".
}

TEST_CASE("InputDecoder decodes Alt+Enter, Shift+Enter, bracketed paste, and SGR mouse",
          "[repl][screen]") {
  InputDecoder dec;

  auto e1 = dec.feed("\x1b\r");
  REQUIRE(e1.size() == 1);
  CHECK(std::get<KeyEvent>(e1[0]).key == TermKey::Enter);
  CHECK(std::get<KeyEvent>(e1[0]).alt);

  auto e2 = dec.feed("\x1b[13;2u");
  REQUIRE(e2.size() == 1);
  CHECK(std::get<KeyEvent>(e2[0]).key == TermKey::Enter);
  CHECK(std::get<KeyEvent>(e2[0]).shift);

  auto e3 = dec.feed("\x1b[27;2;13~");
  REQUIRE(e3.size() == 1);
  CHECK(std::get<KeyEvent>(e3[0]).key == TermKey::Enter);
  CHECK(std::get<KeyEvent>(e3[0]).shift);

  // Bracketed paste split across two chunks.
  CHECK(dec.feed("\x1b[200~line1\r\nli").empty());
  auto e4 = dec.feed("ne2\x1b[201~");
  REQUIRE(e4.size() == 1);
  CHECK(std::get<PasteEvent>(e4[0]).text == "line1\nline2");

  // SGR mouse press, drag, release, wheel.
  auto e5 = dec.feed("\x1b[<0;10;5M\x1b[<32;15;5M\x1b[<0;15;5m\x1b[<64;3;2M\x1b[<65;3;2M");
  REQUIRE(e5.size() == 5);
  CHECK(std::get<MouseEvent>(e5[0]).kind == MouseKind::Press);
  CHECK(std::get<MouseEvent>(e5[0]).col == 9);
  CHECK(std::get<MouseEvent>(e5[0]).row == 4);
  CHECK(std::get<MouseEvent>(e5[1]).kind == MouseKind::Drag);
  CHECK(std::get<MouseEvent>(e5[2]).kind == MouseKind::Release);
  CHECK(std::get<MouseEvent>(e5[3]).kind == MouseKind::WheelUp);
  CHECK(std::get<MouseEvent>(e5[4]).kind == MouseKind::WheelDown);

  // Lone Escape stays pending until flushed.
  CHECK(dec.feed("\x1b").empty());
  CHECK(dec.has_pending_escape());
  auto esc = dec.flush_pending_escape();
  REQUIRE(esc.has_value());
  CHECK(std::get<KeyEvent>(*esc).key == TermKey::Escape);
}

TEST_CASE("TUI snapshot layouts at 40x10, 80x24, and 140x40 with tasks, wide chars, and 100k lines",
          "[repl][screen]") {
  ReplTui tui(/*allow_color=*/true);
  tui.append_output("\x1b[32mhello\x1b[0m \xe4\xb8\xad\xe6\x96\x87 \xf0\x9f\x9a\x80\n",
                    OutputLineKind::Stdout);
  tui.append_output("error[S0010]: type mismatch\n", OutputLineKind::Error);
  tui.set_tasks({
      TaskSnapshot{.id = 1,
                   .spawn_line = 3,
                   .function_name = "worker",
                   .state = 3,
                   .cancel_requested = false,
                   .is_waiting = true,
                   .wait_kind = 0,
                   .wait_duration_ms = 4000,
                   .detail = {}},
  });

  ReplEditor ed;
  ed.insert_text("1 + 2");

  // 40x10: tasks pane collapses into help bar badge `[1 tasks]`.
  const ScreenBuffer s40 = tui.compose({40, 10}, ed);
  const std::string t40 = s40.to_plain_text();
  CHECK(t40.contains("[1 tasks]"));
  CHECK_FALSE(t40.contains("Tasks (1)"));
  CHECK(t40.contains("hello"));
  CHECK(t40.contains("error[S0010]"));

  // 80x24: side tasks pane is shown.
  const ScreenBuffer s80 = tui.compose({80, 24}, ed);
  const std::string t80 = s80.to_plain_text();
  CHECK(t80.contains("Tasks (1)"));
  CHECK(t80.contains("#1 worker wait(4s)"));
  CHECK(t80.contains("Shift+drag:select"));

  // 140x40 with 10-line input: all 10 input lines fit.
  ReplEditor ed10;
  for (int i = 0; i < 10; ++i) {
    if (i > 0)
      ed10.insert_newline();
    ed10.insert_text("line " + std::to_string(i));
  }
  const ScreenBuffer s140 = tui.compose({140, 40}, ed10);
  const std::string t140 = s140.to_plain_text();
  CHECK(t140.contains("Tasks (1)"));
  CHECK(t140.contains("line 0"));
  CHECK(t140.contains("line 9"));

  // render_diff emits `\x1b[0m` reset on every updated line so color never bleeds.
  const std::string diff = render_diff(ScreenBuffer{}, s80, /*allow_color=*/true);
  CHECK(diff.contains("\x1b[0m"));
  CHECK(diff.contains("\x1b[32m"));

  // Selection extraction returns plain text without ANSI escapes (`hello` is on row 19 of 80x24).
  tui.set_selection(SelectionRange{
      .anchor_row = 19,
      .anchor_col = 0,
      .end_row = 19,
      .end_col = 10,
      .active = true,
  });
  const std::string sel = tui.extract_selected_text(s80);
  INFO("s80:\n" << t80);
  CHECK_FALSE(sel.contains('\x1b'));
  CHECK(sel.contains("hello"));
  tui.clear_selection();

  // 100,000 lines: bounded ring buffer + fast viewport render (<50 ms).
  ReplTui big(/*allow_color=*/false);
  for (int i = 0; i < 100'050; ++i)
    big.append_output("row " + std::to_string(i) + "\n", OutputLineKind::Stdout);
  CHECK(big.line_count() == kMaxOutputLines);

  const auto t0 = std::chrono::steady_clock::now();
  const ScreenBuffer sb = big.compose({80, 24}, ed);
  (void)render_diff(ScreenBuffer{}, sb, /*allow_color=*/false);
  const auto elapsed_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
          .count();
  CHECK(elapsed_ms < 50);
  CHECK(sb.to_plain_text().contains("row 100049"));
}

TEST_CASE("ReplHistory handles framing, 0600 perms, damaged files, fallbacks, and concurrency",
          "[repl][screen]") {
  // Multi-line framing round-trip (including backslash, LF, CR, NUL).
  std::string tricky = "fun f() {\n  return \"a\\b\r\n\";\n}";
  tricky.push_back('\0');
  const std::string encoded = encode_history_entry(tricky);
  CHECK_FALSE(encoded.contains('\n'));
  CHECK(decode_history_entry(encoded) == tricky);
  CHECK_FALSE(decode_history_entry("trailing\\").has_value());
  CHECK_FALSE(decode_history_entry("bad\\qesc").has_value());

  const TempDir dir("hist");
  const fs::path hpath = dir.path / "repl_history";

  // Write, check 0600 perms, leading-space exclusion, and reload.
  {
    ReplHistory h(hpath, 100);
    REQUIRE(h.load().has_value());
    REQUIRE(h.append("var a = 1;").has_value());
    REQUIRE(h.append(" secret command").has_value()); // Leading space: not saved.
    REQUIRE(h.append("fun f() {\n  return 2;\n}").has_value());
    CHECK(h.entries().size() == 2);
  }
  struct stat st{};
  REQUIRE(::stat(hpath.c_str(), &st) == 0);
  CHECK((st.st_mode & 0777) == 0600);

  // Append a damaged line and a truncated final line; valid entries still load cleanly.
  {
    std::ofstream ofs(hpath, std::ios::app);
    ofs << "bad\\q\n";
    ofs << "truncated_without_newline";
  }
  {
    ReplHistory h(hpath, 100);
    REQUIRE(h.load().has_value());
    REQUIRE(h.entries().size() == 2);
    CHECK(h.entries()[0] == "var a = 1;");
    CHECK(h.entries()[1] == "fun f() {\n  return 2;\n}");
    CHECK(h.search_backward("return", 1) == std::optional<std::size_t>(1));
    CHECK_FALSE(h.search_backward("missing", 1).has_value());
  }

  // Concurrent sessions appending while compacting past cap: zero corruption, exact cap, 0600.
  const fs::path cpath = dir.path / "concurrent_history";
  constexpr std::size_t kCap = 40;
  constexpr int kPerThread = 60;
  std::thread t1([&] {
    ReplHistory h(cpath, kCap);
    for (int i = 0; i < kPerThread; ++i)
      REQUIRE(h.append("sessionA_" + std::to_string(i)).has_value());
  });
  std::thread t2([&] {
    ReplHistory h(cpath, kCap);
    for (int i = 0; i < kPerThread; ++i)
      REQUIRE(h.append("sessionB_" + std::to_string(i)).has_value());
  });
  t1.join();
  t2.join();

  ReplHistory check(cpath, kCap);
  REQUIRE(check.load().has_value());
  CHECK(check.entries().size() == kCap);
  for (const std::string& e : check.entries())
    CHECK((e.starts_with("sessionA_") || e.starts_with("sessionB_")));
  REQUIRE(::stat(cpath.c_str(), &st) == 0);
  CHECK((st.st_mode & 0777) == 0600);

  // Read-only directory falls back cleanly with one-time notice.
  const fs::path ro_dir = dir.path / "readonly";
  fs::create_directories(ro_dir);
  fs::permissions(ro_dir, fs::perms::owner_read | fs::perms::owner_exec);
  if (::geteuid() != 0) {
    ReplHistory ro_hist(ro_dir / "repl_history", 10);
    CHECK_FALSE(ro_hist.append("hello").has_value());
    CHECK_FALSE(ro_hist.is_persistent());
    CHECK_FALSE(ro_hist.take_notice().empty());
    CHECK(ro_hist.take_notice().empty()); // One-time notice.
  }
  fs::permissions(ro_dir, fs::perms::owner_all);
}

TEST_CASE("REPL @save and @load round-trip .tul scripts and .txt transcripts cleanly",
          "[repl][screen]") {
  const TempDir dir("save_load");
  const fs::path tul_file = dir.path / "work.tul";
  const fs::path txt_file = dir.path / "work.txt";

  ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  REQUIRE(repl.eval_line("fun f(x: i64) -> i64 { return x + 1; }", out, err) == 0);
  REQUIRE(repl.eval_line("fun f(x: i64) -> i64 { return x * 2; }", out, err) == 0);
  REQUIRE(repl.eval_line("fun temp() -> i64 { return 999; }", out, err) == 0);
  REQUIRE(repl.eval_line("@forget temp", out, err) == 0);
  REQUIRE(repl.eval_line("var a = f(5);", out, err) == 0);
  REQUIRE(repl.eval_line("a += 3;", out, err) == 0);
  REQUIRE(repl.eval_line("a", out, err) == 0);
  CHECK(out.str().contains("13 : i64"));

  // First @save succeeds.
  out.str("");
  err.str("");
  REQUIRE(repl.eval_line("@save \"" + tul_file.string() + "\"", out, err) == 0);
  const std::string saved_tul = read_file_str(tul_file);
  CHECK(saved_tul.contains("x * 2"));
  CHECK_FALSE(saved_tul.contains("x + 1"));
  CHECK_FALSE(saved_tul.contains("temp"));
  CHECK(saved_tul.contains("var a = f(5);"));
  CHECK(saved_tul.contains("a += 3;"));

  // Overwrite refused without `@save!`, allowed with `@save!`.
  err.str("");
  CHECK(repl.eval_line("@save \"" + tul_file.string() + "\"", out, err) == 1);
  CHECK(err.str().contains("@save!"));
  err.str("");
  REQUIRE(repl.eval_line("@save! \"" + tul_file.string() + "\"", out, err) == 0);

  // Transcript saved to .txt.
  REQUIRE(repl.eval_line("@save \"" + txt_file.string() + "\"", out, err) == 0);
  const std::string saved_txt = read_file_str(txt_file);
  CHECK(saved_txt.contains("13 : i64"));

  // @reset then @load work.tul restores function AND statement state cleanly.
  out.str("");
  err.str("");
  REQUIRE(repl.eval_line("@reset", out, err) == 0);
  REQUIRE(repl.eval_line("@load \"" + tul_file.string() + "\"", out, err) == 0);
  out.str("");
  err.str("");
  REQUIRE(repl.eval_line("a", out, err) == 0);
  CHECK(err.str().empty());
  CHECK(out.str() == "13 : i64\n");
}

TEST_CASE("REPL PTY tests cover fullscreen mode, sanitization, SIGWINCH, --plain, and TERM=dumb",
          "[repl][screen][pty]") {
  const std::string tulia_bin = TULIA_EXECUTABLE;
  const TempDir dir("pty");
  const std::string xdg_env = "XDG_STATE_HOME=" + dir.path.string();

  // 1. `--plain` suppresses alternate screen.
  {
    PtyProcess p;
    REQUIRE(p.spawn({tulia_bin, "repl", "--plain", "--no-history", "--root=" + dir.path.string()},
                    {"TERM=xterm-256color"}, 80, 24));
    const std::string prompt = p.read_until("> ");
    CHECK(prompt.contains("'@self' is " + fs::canonical(dir.path).string()));
    CHECK_FALSE(prompt.contains("\x1b[?1049h"));
    p.send("1 + 2\n@quit\n");
    const std::string rest = p.drain_remaining();
    CHECK(rest.contains("3 : i64"));
    CHECK(p.wait_exit() == 0);
  }

  // 2. `TERM=dumb` falls back to plain mode with no ANSI colors.
  {
    PtyProcess p;
    REQUIRE(p.spawn({tulia_bin, "repl", "--no-history"}, {"TERM=dumb"}, 80, 24));
    const std::string prompt = p.read_until("> ");
    CHECK_FALSE(prompt.contains("\x1b[?1049h"));
    p.send("2 + 3\n@quit\n");
    const std::string rest = p.drain_remaining();
    CHECK(rest.contains("5 : i64"));
    CHECK_FALSE(rest.contains("\x1b[32m"));
    CHECK(p.wait_exit() == 0);
  }

  // 3. Full-screen mode: enters alt screen, handles Alt+Enter, bracketed paste, OSC 52
  //    sanitization, SIGWINCH, unset HOME fallback, and clean terminal restoration.
  {
    PtyProcess p;
    REQUIRE(p.spawn({tulia_bin, "repl"}, {"TERM=xterm-256color", "HOME", "XDG_STATE_HOME", xdg_env},
                    80, 24));
    std::string transcript = p.read_until("Shift+drag:select");
    CHECK(transcript.contains("\x1b[?1049h"));
    transcript += p.read_until("'@self' is ");
    CHECK(transcript.contains("'@self' is "));

    // Bracketed paste of a multi-line function inserts without executing line by line.
    p.send("\x1b[200~fun add2(x: i64) -> i64 {\r\n  return x + 2;\r\n}\x1b[201~");
    transcript += p.read_until("... }");
    p.send("\r");
    // Wait until the pasted function is echoed to the output pane (declaration accepted).
    transcript += p.read_until("> fun add2");

    // Alt+Enter inserts a newline even when line is complete. Use formatted output so `read_until`
    // matches runtime output rather than the typed input echo.
    p.send("var z = 40;\x1b\rprintln(f\"SUM={add2(z)}\");\r");
    transcript += p.read_until("SUM=42", 20000);
    INFO("after SUM=42:\n" << transcript);
    CHECK(transcript.contains("SUM=42"));

    // Program output attempting OSC 52 spoofing MUST NOT emit raw `\x1b]52;`. Split the sentinel
    // inside interpolation so `read_until` matches only program stdout, never the input echo.
    p.send("println(f\"\\x1b]52;c;c3Bvb2Y=\\x07{\"CLEAN\"}_OK\");\r");
    const std::string after_osc = p.read_until("CLEAN_OK", 15000);
    CHECK_FALSE(after_osc.contains("\x1b]52;"));
    CHECK(after_osc.contains("CLEAN_OK"));

    // Ctrl-R reverse history search works interactively.
    p.send("\x12"
           "add2");
    const std::string search_out = p.read_until("reverse-i-search");
    CHECK(search_out.contains("reverse-i-search"));
    p.send("\x1b"); // Cancel search.
    std::this_thread::sleep_for(std::chrono::milliseconds(80));

    // Mouse wheel scroll renders without crashing.
    p.send("\x1b[<64;10;5M\x1b[<65;10;5M");

    // SIGWINCH resize while running.
    p.resize(120, 32);
    (void)::kill(p.pid, SIGWINCH);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    p.send("7 * 7\r");
    const std::string after_resize = p.read_until("49 : i64", 15000);
    CHECK(after_resize.contains("49 : i64"));

    // SIGTSTP / SIGCONT restores alternate screen on stop and re-enters on resume.
    // Note: in a `setsid()` orphaned process group, POSIX ignores `SIG_DFL` `SIGTSTP` so the
    // child may immediately resume; `rx_buf` preserves both sequences in order.
    (void)::kill(p.pid, SIGTSTP);
    const std::string tstp_out = p.read_until("\x1b[?1049l", 3000);
    CHECK(tstp_out.contains("\x1b[?1049l"));
    (void)::kill(p.pid, SIGCONT);
    const std::string cont_out = p.read_until("\x1b[?1049h", 3000);
    CHECK(cont_out.contains("\x1b[?1049h"));

    // Clean exit restores normal screen (`\x1b[?1049l`).
    p.send("@quit\r");
    const std::string exit_out = p.drain_remaining();
    INFO("exit_out len=" << exit_out.size());
    CHECK(exit_out.contains("\x1b[?1049l"));
    CHECK(p.wait_exit() == 0);
  }

  // 4. `NO_COLOR=1` in full-screen mode disables SGR colors.
  {
    PtyProcess p;
    REQUIRE(p.spawn({tulia_bin, "repl", "--no-history"}, {"TERM=xterm-256color", "NO_COLOR=1"}, 80,
                    24));
    (void)p.read_until("Shift+drag:select");
    p.send("3 + 4\r");
    const std::string res = p.read_until("7 : i64", 15000);
    CHECK(res.contains("7 : i64"));
    CHECK_FALSE(res.contains("\x1b[32m"));
    p.send("@quit\r");
    (void)p.drain_remaining();
    CHECK(p.wait_exit() == 0);
  }
}
