/// @file
/// @brief Full-screen alternate-screen REPL pane layout, bounded ring buffer, differential
///        renderer, and mouse/clipboard selection engine.

#ifndef TULIA_LIB_DRIVER_REPL_TUI_HPP
#define TULIA_LIB_DRIVER_REPL_TUI_HPP

#include "repl_editor.hpp"
#include "repl_history.hpp"
#include "repl_screen.hpp"
#include "repl_session.hpp"
#include "repl_term.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tulia::driver::repl {

/// Maximum retained output lines in the bounded scrollback ring buffer.
inline constexpr std::size_t kMaxOutputLines = 100'000;
/// Maximum retained output bytes in the bounded scrollback ring buffer (64 MiB).
inline constexpr std::size_t kMaxOutputBytes = 64ULL * 1024ULL * 1024ULL;
/// Minimum terminal width at which the side tasks pane is shown when tasks exist.
inline constexpr int kMinWidthForTasksPane = 72;

/// @brief Visual category of one output line in the scrollback buffer.
enum class OutputLineKind : std::uint8_t {
  Stdout,
  Stderr,
  Result,
  Error,
  Warning,
  Notice,
  InputEcho,
};

/// @brief One sanitized line stored in the bounded scrollback ring buffer.
struct OutputLine {
  std::string text;                             ///< Sanitized UTF-8 text (may contain safe SGR).
  OutputLineKind kind = OutputLineKind::Stdout; ///< Semantic category for default styling.
};

/// @brief One terminal cell inside a rendered screen grid.
struct ScreenCell {
  std::string text = " ";    ///< UTF-8 character (`""` for wide-char continuation cell).
  std::string sgr;           ///< Optional active SGR prefix (empty when plain).
  bool is_wide_cont = false; ///< `true` for the second column of a double-width character.
  bool selected = false;     ///< `true` when highlighted by mouse selection.

  /// @brief Compares two cells for exact visual equality.
  /// @return `true` when text, style, continuation, and selection match.
  bool operator==(const ScreenCell&) const = default;
};

/// @brief Geometry of all panes computed for a given viewport size and task count.
struct PaneLayout {
  int cols = 80;           ///< Total viewport width in columns.
  int rows = 24;           ///< Total viewport height in rows.
  int out_x = 0;           ///< Output pane left column.
  int out_y = 0;           ///< Output pane top row.
  int out_w = 80;          ///< Output pane width in columns.
  int out_h = 21;          ///< Output pane height in rows.
  bool show_tasks = false; ///< `true` when the side tasks pane is visible.
  int tasks_x = 0;         ///< Tasks pane left column.
  int tasks_w = 0;         ///< Tasks pane width in columns.
  int divider_y = 21;      ///< Row index of the horizontal divider.
  int input_y = 22;        ///< Input pane top row.
  int input_h = 1;         ///< Input pane height in rows.
  int help_y = 23;         ///< Row index of the bottom help bar.
};

/// @brief Cell-matrix snapshot produced by `ReplTui::compose()`.
struct ScreenBuffer {
  int cols = 0;                  ///< Buffer width in columns.
  int rows = 0;                  ///< Buffer height in rows.
  int cursor_col = 0;            ///< Hardware cursor 0-based column.
  int cursor_row = 0;            ///< Hardware cursor 0-based row.
  std::vector<ScreenCell> cells; ///< Row-major cell grid of size `rows * cols`.

  /// @brief Returns mutable cell at `(row, col)`.
  /// @param row 0-based row.
  /// @param col 0-based column.
  /// @return Cell reference.
  [[nodiscard]] ScreenCell& at(int row, int col) {
    return cells[static_cast<std::size_t>(row) * static_cast<std::size_t>(cols) +
                 static_cast<std::size_t>(col)];
  }

  /// @brief Returns immutable cell at `(row, col)`.
  /// @param row 0-based row.
  /// @param col 0-based column.
  /// @return Const cell reference.
  [[nodiscard]] const ScreenCell& at(int row, int col) const {
    return cells[static_cast<std::size_t>(row) * static_cast<std::size_t>(cols) +
                 static_cast<std::size_t>(col)];
  }

  /// @brief Renders the buffer as plain UTF-8 lines joined by `\n` (for snapshot tests).
  /// @return Multi-line plain text without ANSI escapes.
  [[nodiscard]] std::string to_plain_text() const;
};

/// @brief Optional active mouse drag selection inside the output pane.
struct SelectionRange {
  int anchor_row = 0;  ///< Selection start 0-based row.
  int anchor_col = 0;  ///< Selection start 0-based column.
  int end_row = 0;     ///< Selection end 0-based row.
  int end_col = 0;     ///< Selection end 0-based column.
  bool active = false; ///< `true` when a selection is active.

  /// @brief Returns normalized `(start_row, start_col, end_row, end_col)`.
  /// @param[out] r0 Smaller (top) row index.
  /// @param[out] c0 Start column index on row @p r0.
  /// @param[out] r1 Larger (bottom) row index.
  /// @param[out] c1 End column index on row @p r1.
  void normalized(int& r0, int& c0, int& r1, int& c1) const noexcept;
};

/// @brief Computes differential ANSI escape sequences transforming @p prev into @p curr.
///
/// Always resets styles with `\x1b[0m` at the end of every updated row when @p allow_color is
/// `true` so colors never bleed across panes.
/// @param prev Previous frame buffer (empty or different size triggers full redraw).
/// @param curr Current frame buffer.
/// @param allow_color Whether to emit SGR sequences.
/// @return Minimal ANSI escape byte string to write to the terminal.
[[nodiscard]] std::string render_diff(const ScreenBuffer& prev, const ScreenBuffer& curr,
                                      bool allow_color);

/// @brief Pure, TTY-independent state and layout/render engine for the full-screen REPL.
class ReplTui {
public:
  /// @brief Constructs an empty TUI engine.
  /// @param allow_color Whether safe SGR sequences are preserved and emitted.
  explicit ReplTui(bool allow_color = true);

  /// @brief Appends sanitized raw output text of category @p kind (splitting on `\n` and merging
  ///        into the trailing partial line when not yet newline-terminated).
  /// @param chunk Raw text from program output, diagnostics, or notices.
  /// @param kind Output category.
  void append_output(std::string_view chunk, OutputLineKind kind);

  /// @brief Ensures the current trailing partial line (if any) is terminated before a new event.
  void finish_partial_line();

  /// @brief Appends a formatted input echo line (`> ...` / `... ...`) to the scrollback buffer.
  /// @param input Full submitted input text.
  void append_input_echo(std::string_view input);

  /// @brief Returns the number of stored lines in the scrollback ring buffer.
  /// @return Line count (never exceeds `kMaxOutputLines`).
  [[nodiscard]] std::size_t line_count() const noexcept {
    return lines_.size();
  }

  /// @brief Returns the approximate byte count retained by the scrollback ring buffer.
  /// @return Byte count (bounded by `kMaxOutputBytes`).
  [[nodiscard]] std::size_t byte_count() const noexcept {
    return total_bytes_;
  }

  /// @brief Updates the live background task snapshot shown in the side tasks pane.
  /// @param tasks Current active tasks.
  void set_tasks(std::vector<TaskSnapshot> tasks);

  /// @brief Returns current task list.
  /// @return Const reference to task snapshots.
  [[nodiscard]] const std::vector<TaskSnapshot>& tasks() const noexcept {
    return tasks_;
  }

  /// @brief Scrolls the output pane up (positive) or down (negative) by @p delta lines.
  /// @param delta Signed line offset.
  void scroll_output(int delta) noexcept;

  /// @brief Scrolls the tasks pane up (positive) or down (negative) by @p delta lines.
  /// @param delta Signed line offset.
  void scroll_tasks(int delta) noexcept;

  /// @brief Resets output scroll back to the live bottom tail.
  void scroll_output_to_bottom() noexcept {
    out_scroll_ = 0;
  }

  /// @brief Returns current output scroll offset (`0` = following tail).
  /// @return Lines scrolled above bottom.
  [[nodiscard]] std::size_t output_scroll() const noexcept {
    return out_scroll_;
  }

  /// @brief Sets optional temporary status message shown in the help/divider bar.
  /// @param text Short plain status text.
  void set_status_message(std::string text);

  /// @brief Configures active `Ctrl-R` incremental reverse search indicator.
  /// @param active Whether search mode is active.
  /// @param query Current search query.
  /// @param match Matched history entry preview (empty if none).
  void set_search_state(bool active, std::string query, std::string match);

  /// @brief Updates mouse drag selection range in viewport coordinates.
  /// @param sel New selection range.
  void set_selection(const SelectionRange& sel) noexcept {
    selection_ = sel;
  }

  /// @brief Clears any active mouse selection.
  void clear_selection() noexcept {
    selection_.active = false;
  }

  /// @brief Extracts plain text covered by the current selection in @p screen (stripping SGR).
  /// @param screen Last composed screen buffer.
  /// @return Selected plain text joined by `\n`, or empty if no selection is active.
  [[nodiscard]] std::string extract_selected_text(const ScreenBuffer& screen) const;

  /// @brief Computes pane layout geometry for viewport @p size and @p input_line_count.
  /// @param size Terminal dimensions.
  /// @param input_line_count Number of logical lines currently in the input editor.
  /// @return Computed PaneLayout.
  [[nodiscard]] PaneLayout compute_layout(TermSize size, std::size_t input_line_count) const;

  /// @brief Composes the complete ScreenBuffer for viewport @p size and @p editor state.
  /// @param size Terminal dimensions.
  /// @param editor Current multi-line input editor.
  /// @return Composed cell buffer ready for diff rendering or snapshot inspection.
  [[nodiscard]] ScreenBuffer compose(TermSize size, const ReplEditor& editor) const;

  /// @brief Returns whether @p allow_color was enabled on this TUI.
  /// @return Color flag.
  [[nodiscard]] bool allow_color() const noexcept {
    return allow_color_;
  }

  /// @brief Records the current input pane vertical scroll offset (updated during `compose`).
  /// @param offset First visible logical input line index.
  void set_input_scroll(std::size_t offset) noexcept {
    input_scroll_ = offset;
  }

  /// @brief Returns the last computed input pane vertical scroll offset.
  /// @return First visible logical input line index.
  [[nodiscard]] std::size_t input_scroll() const noexcept {
    return input_scroll_;
  }

private:
  bool allow_color_ = true;
  std::deque<OutputLine> lines_;
  std::size_t total_bytes_ = 0;
  bool trailing_partial_ = false;
  OutputLineKind partial_kind_ = OutputLineKind::Stdout;
  OutputSanitizer out_sanitizer_;
  OutputSanitizer err_sanitizer_;
  std::vector<TaskSnapshot> tasks_;
  std::size_t out_scroll_ = 0;
  std::size_t tasks_scroll_ = 0;
  mutable std::size_t input_scroll_ = 0;
  std::string status_msg_;
  bool search_active_ = false;
  std::string search_query_;
  std::string search_match_;
  SelectionRange selection_;

  void push_line(std::string text, OutputLineKind kind);
  void append_to_tail(std::string_view text, OutputLineKind kind);
  void evict_if_needed();
  void put_text(ScreenBuffer& buf, int row, int x, int max_w, std::string_view text,
                std::string_view default_sgr, bool check_sel = false) const;
};

/// @brief Live alternate-screen REPL screen implementing `ReplScreen` with 60 Hz differential
///        redraw, lexer-backed completeness, history search, mouse interaction, and OSC 52 copy.
class FullscreenReplScreen final : public ReplScreen {
public:
  /// @brief Callback invoked periodically to fetch live background task snapshots.
  using TaskPoller = std::function<std::vector<TaskSnapshot>()>;
  /// @brief Callback invoked to drain asynchronous background output from the session child.
  using OutputDrainer = std::function<void()>;
  /// @brief Callback invoked to check whether a snippet is syntactically complete.
  using CompletenessFn = std::function<bool(std::string_view)>;
  /// @brief Callback invoked when `Ctrl-C` is pressed while a line is actively executing.
  using InterruptFn = std::function<void()>;

  /// @brief Constructs and enters the full-screen REPL UI.
  /// @param in_fd Terminal input descriptor (usually `STDIN_FILENO`).
  /// @param out_fd Terminal output descriptor (usually `STDOUT_FILENO`).
  /// @param history Persistent history store (caller controls `--no-history`).
  /// @param allow_color Whether ANSI colors should be rendered.
  /// @param is_complete Completeness predicate (defaults to always complete).
  FullscreenReplScreen(int in_fd, int out_fd, ReplHistory& history, bool allow_color,
                       CompletenessFn is_complete);

  /// @brief Restores normal terminal state cleanly.
  ~FullscreenReplScreen() override;

  /// @brief Returns `true` if raw alternate-screen mode was activated successfully.
  /// @return Active flag.
  [[nodiscard]] bool is_active() const noexcept {
    return guard_.is_active();
  }

  /// @brief Installs callbacks used while idling at the prompt to keep output and tasks live.
  /// @param drainer Callback draining child stdout/stderr.
  /// @param poller Callback querying active tasks.
  /// @param extra_poll_fds Additional fds to monitor (child stdout/stderr/proto).
  void set_live_hooks(OutputDrainer drainer, TaskPoller poller, std::vector<int> extra_poll_fds);

  /// @brief Updates the list of child fds polled while waiting for user input.
  /// @param fds Child pipe fds.
  void set_child_fds(std::vector<int> fds);

  /// @brief Installs callback triggered on `Ctrl-C` during active line execution.
  /// @param fn Interrupt callback.
  void set_interrupt_handler(InterruptFn fn);

  /// @brief Processes any immediately available keystrokes/mouse/resize events while a line is
  ///        executing (type-ahead and responsive Ctrl-C / scroll during heavy output).
  /// @param input_readable Whether `poll()` reported `POLLIN` on the terminal input fd.
  /// @param input_hup Whether `poll()` reported `POLLHUP` on the terminal input fd.
  void poll_input_during_exec(bool input_readable, bool input_hup = false);

  /// @brief Forces an immediate differential render if enough time passed (or @p force is `true`).
  /// @param force When `true`, bypasses the 60 Hz frame limiter.
  void render(bool force = false);

  /// @brief Reads the next complete input snippet (handling multi-line editing, history, Ctrl-R,
  ///        bracketed paste, mouse, `SIGWINCH`, and `SIGTSTP`/`SIGCONT`).
  /// @param continuation Unused in full-screen mode (editor owns full multi-line buffer).
  /// @return Submitted input snippet, or `std::nullopt` on EOF / Ctrl-D.
  [[nodiscard]] std::optional<InputLine> read_line(bool continuation) override;

  /// @brief Emits one REPL event into the output pane with 60 Hz rate-limited redraw.
  /// @param event Event to display.
  void emit(const ReplEvent& event) override;

private:
  int in_fd_ = -1;
  int out_fd_ = -1;
  RawTerminalGuard guard_;
  ReplHistory& history_;
  CompletenessFn is_complete_;
  OutputDrainer drainer_;
  TaskPoller task_poller_;
  InterruptFn on_interrupt_;
  std::vector<int> child_fds_;
  InputDecoder decoder_;
  ReplEditor editor_;
  ReplTui tui_;
  ScreenBuffer prev_buf_;
  TermSize size_{80, 24};
  std::optional<std::size_t> history_idx_;
  std::string history_draft_;
  bool search_active_ = false;
  std::string search_query_;
  std::optional<std::size_t> search_match_idx_;
  bool dirty_ = true;
  bool in_exec_ = false;
  SelectionRange active_sel_;
  std::chrono::steady_clock::time_point last_render_{};
  std::chrono::steady_clock::time_point last_task_poll_{};
  std::optional<InputLine> pending_submit_;
  bool eof_requested_ = false;

  bool handle_event(const TermEvent& ev, bool& submitted, std::string& submitted_text);
  bool handle_key(const KeyEvent& ev, bool& submitted, std::string& submitted_text);
  bool handle_search_key(const KeyEvent& ev, bool& submitted, std::string& submitted_text);
  void handle_mouse(const MouseEvent& ev);
  void update_search_match(bool step_backward);
  void handle_signals();
  void read_and_process_input(bool& submitted, std::string& submitted_text, bool is_hup);
};

} // namespace tulia::driver::repl

#endif // TULIA_LIB_DRIVER_REPL_TUI_HPP
