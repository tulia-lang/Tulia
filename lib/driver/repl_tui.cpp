/// @file
/// @brief Implementation of the full-screen REPL pane layout, bounded ring buffer, differential
///        renderer, mouse selection/OSC 52 copy, and interactive screen loop.

#include "repl_tui.hpp"

#include "tulia/support/format.hpp"

#include <algorithm>
#include <cerrno>
#include <poll.h>
#include <unistd.h>

namespace tulia::driver::repl {

namespace {

constexpr std::chrono::milliseconds kFrameInterval{16}; // ~60 Hz redraw cap
constexpr std::chrono::milliseconds kTaskPollInterval{500};
constexpr std::size_t kMaxSgrLen = 64;
constexpr int kTabStop = 4;

/// @brief Visual wrap segment of one logical output line.
struct WrappedRow {
  std::string_view text;
  std::string start_sgr;
  bool starts_with_sgr = false;
};

/// @brief Default SGR styling for semantic output line categories.
std::string_view default_sgr_for(OutputLineKind kind, bool allow_color) noexcept {
  if (!allow_color)
    return {};
  switch (kind) {
  case OutputLineKind::Stdout:
    return {};
  case OutputLineKind::Stderr:
  case OutputLineKind::Error:
    return "\x1b[31m";
  case OutputLineKind::Result:
    return "\x1b[32m";
  case OutputLineKind::Warning:
    return "\x1b[33m";
  case OutputLineKind::Notice:
    return "\x1b[36m";
  case OutputLineKind::InputEcho:
    return "\x1b[2m";
  }
  return {};
}

/// @brief Returns length of a valid SGR sequence starting at `text[0]`, or `0` if not SGR.
std::size_t sgr_seq_len(std::string_view text) noexcept {
  if (text.size() < 3 || text[0] != '\x1b' || text[1] != '[')
    return 0;
  const std::size_t end = text.find('m', 2);
  if (end == std::string_view::npos || end - 2 > kMaxSgrLen)
    return 0;
  for (std::size_t i = 2; i < end; ++i) {
    const char c = text[i];
    if (!((c >= '0' && c <= '9') || c == ';' || c == ':'))
      return 0;
  }
  return end + 1;
}

/// @brief Soft-wraps one line to terminal width @p max_w cells, tracking active SGR across wraps.
std::vector<WrappedRow> wrap_line(std::string_view line, int max_w, std::string_view initial_sgr) {
  std::vector<WrappedRow> rows;
  if (max_w <= 0)
    return rows;
  const auto wlimit = static_cast<std::size_t>(max_w);
  std::string active_sgr(initial_sgr);
  std::string row_start_sgr = active_sgr;
  std::size_t row_start = 0;
  std::size_t col = 0;
  std::size_t i = 0;

  while (i < line.size()) {
    const std::size_t sgr_len = sgr_seq_len(line.substr(i));
    if (sgr_len > 0) {
      const std::string_view seq = line.substr(i, sgr_len);
      if (seq == "\x1b[0m" || seq == "\x1b[m")
        active_sgr.clear();
      else
        active_sgr = std::string(seq);
      i += sgr_len;
      continue;
    }

    const DecodedUtf8 d = decode_utf8_one(line.substr(i));
    const std::size_t cw = d.cp == '\t' ? (kTabStop - (col % kTabStop))
                                        : static_cast<std::size_t>(char_display_width(d.cp));
    if (col > 0 && col + cw > wlimit) {
      rows.push_back(WrappedRow{
          .text = line.substr(row_start, i - row_start),
          .start_sgr = row_start_sgr,
          .starts_with_sgr = !row_start_sgr.empty(),
      });
      row_start = i;
      row_start_sgr = active_sgr;
      col = 0;
    }
    col += cw;
    i += d.bytes;
  }

  rows.push_back(WrappedRow{
      .text = line.substr(row_start, line.size() - row_start),
      .start_sgr = row_start_sgr,
      .starts_with_sgr = !row_start_sgr.empty(),
  });
  return rows;
}

/// @brief Formats one live task snapshot into a concise pane row.
std::string format_pane_task(const TaskSnapshot& t) {
  std::string state = t.cancel_requested ? "cancel"
                      : (t.is_waiting || t.state == 3)
                          ? "wait"
                          : (t.state == 0 ? "queue" : (t.state == 4 ? "done" : "run"));
  if (t.is_waiting) {
    const std::int64_t secs = t.wait_duration_ms / 1000;
    return support::format("#{} {} {}({}s)", t.id, t.function_name, state, secs);
  }
  return support::format("#{} {} {}", t.id, t.function_name, state);
}

/// @brief Trims trailing ASCII spaces from @p s.
void rtrim_spaces(std::string& s) {
  while (!s.empty() && s.back() == ' ')
    s.pop_back();
}

} // namespace

std::string ScreenBuffer::to_plain_text() const {
  std::string out;
  for (int r = 0; r < rows; ++r) {
    std::string line;
    for (int c = 0; c < cols; ++c) {
      const ScreenCell& cell = at(r, c);
      if (cell.is_wide_cont)
        continue;
      line += cell.text.empty() ? " " : cell.text;
    }
    rtrim_spaces(line);
    out += line;
    if (r + 1 < rows)
      out.push_back('\n');
  }
  return out;
}

void SelectionRange::normalized(int& r0, int& c0, int& r1, int& c1) const noexcept {
  if (anchor_row < end_row || (anchor_row == end_row && anchor_col <= end_col)) {
    r0 = anchor_row;
    c0 = anchor_col;
    r1 = end_row;
    c1 = end_col;
  } else {
    r0 = end_row;
    c0 = end_col;
    r1 = anchor_row;
    c1 = anchor_col;
  }
}

std::string render_diff(const ScreenBuffer& prev, const ScreenBuffer& curr, bool allow_color) {
  std::string out;
  const bool full = (prev.cols != curr.cols || prev.rows != curr.rows || prev.cells.empty());
  out += "\x1b[?25l";
  if (full)
    out += "\x1b[2J";

  for (int r = 0; r < curr.rows; ++r) {
    bool row_dirty = full;
    if (!row_dirty) {
      for (int c = 0; c < curr.cols; ++c) {
        if (prev.at(r, c) != curr.at(r, c)) {
          row_dirty = true;
          break;
        }
      }
    }
    if (!row_dirty)
      continue;

    out += support::format("\x1b[{};1H", r + 1);
    std::string cur_sgr;
    bool cur_sel = false;

    for (int c = 0; c < curr.cols; ++c) {
      const ScreenCell& cell = curr.at(r, c);
      if (cell.is_wide_cont)
        continue;

      const std::string_view want_sgr =
          allow_color ? std::string_view(cell.sgr) : std::string_view{};
      const bool want_sel = cell.selected;
      if (want_sgr != cur_sgr || want_sel != cur_sel) {
        out += "\x1b[0m";
        if (!want_sgr.empty())
          out.append(want_sgr);
        if (want_sel)
          out += "\x1b[7m";
        cur_sgr = std::string(want_sgr);
        cur_sel = want_sel;
      }
      out.append(cell.text.empty() ? " " : cell.text);
    }
    // Always reset SGR at the end of every rendered line so styles never bleed across panes.
    if (allow_color || !cur_sgr.empty() || cur_sel)
      out += "\x1b[0m";
  }

  const int crow = std::clamp(curr.cursor_row, 0, std::max(0, curr.rows - 1)) + 1;
  const int ccol = std::clamp(curr.cursor_col, 0, std::max(0, curr.cols - 1)) + 1;
  out += support::format("\x1b[{};{}H\x1b[?25h", crow, ccol);
  return out;
}

ReplTui::ReplTui(bool allow_color) : allow_color_(allow_color) {}

void ReplTui::evict_if_needed() {
  while (lines_.size() > kMaxOutputLines || (lines_.size() > 1 && total_bytes_ > kMaxOutputBytes)) {
    total_bytes_ -= lines_.front().text.size();
    lines_.pop_front();
    if (out_scroll_ > 0 && out_scroll_ >= lines_.size())
      out_scroll_ = lines_.size() - 1;
  }
}

void ReplTui::push_line(std::string text, OutputLineKind kind) {
  total_bytes_ += text.size();
  lines_.push_back(OutputLine{.text = std::move(text), .kind = kind});
  evict_if_needed();
}

void ReplTui::append_to_tail(std::string_view text, OutputLineKind kind) {
  if (!trailing_partial_ || lines_.empty() || partial_kind_ != kind) {
    push_line(std::string(text), kind);
    trailing_partial_ = true;
    partial_kind_ = kind;
  } else {
    lines_.back().text.append(text);
    total_bytes_ += text.size();
    evict_if_needed();
  }
}

void ReplTui::append_output(std::string_view chunk, OutputLineKind kind) {
  if (chunk.empty())
    return;
  OutputSanitizer& san = (kind == OutputLineKind::Stderr || kind == OutputLineKind::Error)
                             ? err_sanitizer_
                             : out_sanitizer_;
  const std::string clean = san.sanitize(chunk, allow_color_);
  std::size_t pos = 0;
  while (pos < clean.size()) {
    const std::size_t nl = clean.find('\n', pos);
    if (nl == std::string::npos) {
      append_to_tail(std::string_view(clean).substr(pos), kind);
      break;
    }
    const std::string_view seg = std::string_view(clean).substr(pos, nl - pos);
    if (trailing_partial_ && !lines_.empty() && partial_kind_ == kind) {
      lines_.back().text.append(seg);
      total_bytes_ += seg.size();
      trailing_partial_ = false;
      evict_if_needed();
    } else {
      push_line(std::string(seg), kind);
      trailing_partial_ = false;
    }
    pos = nl + 1;
  }
}

void ReplTui::finish_partial_line() {
  const std::string out_rem = out_sanitizer_.flush();
  if (!out_rem.empty())
    append_to_tail(out_rem, OutputLineKind::Stdout);
  const std::string err_rem = err_sanitizer_.flush();
  if (!err_rem.empty())
    append_to_tail(err_rem, OutputLineKind::Stderr);
  trailing_partial_ = false;
}

void ReplTui::append_input_echo(std::string_view input) {
  finish_partial_line();
  std::size_t pos = 0;
  bool first = true;
  while (pos <= input.size()) {
    const std::size_t nl = input.find('\n', pos);
    const std::string_view seg =
        nl == std::string_view::npos ? input.substr(pos) : input.substr(pos, nl - pos);
    std::string line = first ? "> " : "... ";
    line.append(seg);
    push_line(std::move(line), OutputLineKind::InputEcho);
    first = false;
    if (nl == std::string_view::npos)
      break;
    pos = nl + 1;
  }
}

void ReplTui::set_tasks(std::vector<TaskSnapshot> tasks) {
  tasks_ = std::move(tasks);
  if (tasks_.empty())
    tasks_scroll_ = 0;
  else if (tasks_scroll_ >= tasks_.size())
    tasks_scroll_ = tasks_.size() - 1;
}

void ReplTui::scroll_output(int delta) noexcept {
  if (delta > 0) {
    const auto inc = static_cast<std::size_t>(delta);
    const std::size_t max_scroll = lines_.empty() ? 0 : lines_.size() - 1;
    out_scroll_ = std::min(max_scroll, out_scroll_ + inc);
  } else if (delta < 0) {
    const auto dec = static_cast<std::size_t>(-delta);
    out_scroll_ = dec >= out_scroll_ ? 0 : out_scroll_ - dec;
  }
}

void ReplTui::scroll_tasks(int delta) noexcept {
  if (delta > 0) {
    const auto inc = static_cast<std::size_t>(delta);
    const std::size_t max_scroll = tasks_.empty() ? 0 : tasks_.size() - 1;
    tasks_scroll_ = std::min(max_scroll, tasks_scroll_ + inc);
  } else if (delta < 0) {
    const auto dec = static_cast<std::size_t>(-delta);
    tasks_scroll_ = dec >= tasks_scroll_ ? 0 : tasks_scroll_ - dec;
  }
}

void ReplTui::set_status_message(std::string text) {
  status_msg_ = std::move(text);
}

void ReplTui::set_search_state(bool active, std::string query, std::string match) {
  search_active_ = active;
  search_query_ = std::move(query);
  search_match_ = std::move(match);
}

std::string ReplTui::extract_selected_text(const ScreenBuffer& screen) const {
  if (!selection_.active || screen.rows <= 0 || screen.cols <= 0)
    return {};
  int r0 = 0;
  int c0 = 0;
  int r1 = 0;
  int c1 = 0;
  selection_.normalized(r0, c0, r1, c1);
  r0 = std::clamp(r0, 0, screen.rows - 1);
  r1 = std::clamp(r1, 0, screen.rows - 1);
  c0 = std::clamp(c0, 0, screen.cols - 1);
  c1 = std::clamp(c1, 0, screen.cols - 1);

  std::string out;
  for (int r = r0; r <= r1; ++r) {
    const int start_c = (r == r0) ? c0 : 0;
    const int end_c = (r == r1) ? c1 : (screen.cols - 1);
    std::string line;
    for (int c = start_c; c <= end_c; ++c) {
      const ScreenCell& cell = screen.at(r, c);
      if (cell.is_wide_cont)
        continue;
      line += cell.text.empty() ? " " : cell.text;
    }
    rtrim_spaces(line);
    out += line;
    if (r < r1)
      out.push_back('\n');
  }
  return out;
}

PaneLayout ReplTui::compute_layout(TermSize size, std::size_t input_line_count) const {
  PaneLayout lay;
  lay.cols = std::max(1, size.cols);
  lay.rows = std::max(1, size.rows);

  const bool show_tasks = !tasks_.empty() && lay.cols >= kMinWidthForTasksPane;
  lay.show_tasks = show_tasks;
  if (show_tasks) {
    lay.tasks_w = std::clamp(lay.cols / 4, 22, 34);
    lay.out_w = std::max(1, lay.cols - lay.tasks_w - 1);
    lay.tasks_x = lay.out_w + 1;
  } else {
    lay.tasks_w = 0;
    lay.out_w = lay.cols;
    lay.tasks_x = lay.cols;
  }

  const int help_rows = lay.rows >= 2 ? 1 : 0;
  const int divider_rows = lay.rows >= 3 ? 1 : 0;
  const int avail_for_io = std::max(1, lay.rows - help_rows - divider_rows);
  const int max_input = std::min(10, std::max(1, lay.rows / 3));
  const int want_input = static_cast<int>(std::max<std::size_t>(1, input_line_count));
  lay.input_h = std::clamp(want_input, 1, std::min(max_input, avail_for_io));
  lay.out_h = std::max(0, lay.rows - lay.input_h - divider_rows - help_rows);
  lay.out_x = 0;
  lay.out_y = 0;
  lay.divider_y = lay.out_h;
  lay.input_y = lay.out_h + divider_rows;
  lay.help_y = lay.rows - 1;
  return lay;
}

void ReplTui::put_text(ScreenBuffer& buf, int row, int x, int max_w, std::string_view text,
                       std::string_view default_sgr, bool check_sel) const {
  if (row < 0 || row >= buf.rows || max_w <= 0)
    return;
  int sel_r0 = 0;
  int sel_c0 = 0;
  int sel_r1 = 0;
  int sel_c1 = 0;
  if (check_sel && selection_.active)
    selection_.normalized(sel_r0, sel_c0, sel_r1, sel_c1);

  std::string active_sgr(default_sgr);
  int col = 0;
  std::size_t i = 0;
  while (i < text.size() && col < max_w) {
    const std::size_t sgr_len = sgr_seq_len(text.substr(i));
    if (sgr_len > 0) {
      const std::string_view seq = text.substr(i, sgr_len);
      if (allow_color_) {
        if (seq == "\x1b[0m" || seq == "\x1b[m")
          active_sgr = std::string(default_sgr);
        else
          active_sgr = std::string(seq);
      }
      i += sgr_len;
      continue;
    }

    const DecodedUtf8 d = decode_utf8_one(text.substr(i));
    if (d.cp == '\t') {
      const int spaces = kTabStop - (col % kTabStop);
      for (int s = 0; s < spaces && col < max_w; ++s) {
        const int gx = x + col;
        if (gx >= 0 && gx < buf.cols) {
          ScreenCell& cell = buf.at(row, gx);
          cell.text = " ";
          cell.sgr = allow_color_ ? active_sgr : "";
          cell.is_wide_cont = false;
          if (check_sel && selection_.active) {
            cell.selected = (row > sel_r0 || (row == sel_r0 && gx >= sel_c0)) &&
                            (row < sel_r1 || (row == sel_r1 && gx <= sel_c1));
          }
        }
        ++col;
      }
      i += d.bytes;
      continue;
    }

    const int cw = char_display_width(d.cp);
    if (cw == 0) {
      // Combine onto previous cell when present so grapheme modifiers stay visible.
      if (col > 0 && x + col - 1 >= 0 && x + col - 1 < buf.cols) {
        int target = x + col - 1;
        if (buf.at(row, target).is_wide_cont && target > x)
          --target;
        buf.at(row, target).text.append(text.data() + i, d.bytes);
      }
      i += d.bytes;
      continue;
    }
    if (col + cw > max_w)
      break;

    const int gx = x + col;
    if (gx >= 0 && gx < buf.cols) {
      ScreenCell& cell = buf.at(row, gx);
      cell.text.assign(text.data() + i, d.bytes);
      cell.sgr = allow_color_ ? active_sgr : "";
      cell.is_wide_cont = false;
      if (check_sel && selection_.active) {
        cell.selected = (row > sel_r0 || (row == sel_r0 && gx >= sel_c0)) &&
                        (row < sel_r1 || (row == sel_r1 && gx <= sel_c1));
      }
    }
    if (cw == 2 && gx + 1 >= 0 && gx + 1 < buf.cols) {
      ScreenCell& cont = buf.at(row, gx + 1);
      cont.text.clear();
      cont.sgr = allow_color_ ? active_sgr : "";
      cont.is_wide_cont = true;
      if (check_sel && selection_.active) {
        cont.selected = (row > sel_r0 || (row == sel_r0 && gx + 1 >= sel_c0)) &&
                        (row < sel_r1 || (row == sel_r1 && gx + 1 <= sel_c1));
      }
    }
    col += cw;
    i += d.bytes;
  }
}

ScreenBuffer ReplTui::compose(TermSize size, const ReplEditor& editor) const {
  const auto ed_lines = editor.lines();
  const PaneLayout lay = compute_layout(size, ed_lines.size());

  ScreenBuffer buf;
  buf.cols = lay.cols;
  buf.rows = lay.rows;
  buf.cells.resize(static_cast<std::size_t>(lay.cols) * static_cast<std::size_t>(lay.rows));

  // 1. Output pane: wrap backward from tail (O(viewport_height), fast even at 100,000 lines).
  if (lay.out_h > 0 && !lines_.empty()) {
    const std::size_t end_line = lines_.size() > out_scroll_ ? (lines_.size() - out_scroll_) : 1;
    std::vector<std::pair<WrappedRow, OutputLineKind>> visible_rows;
    visible_rows.reserve(static_cast<std::size_t>(lay.out_h) + 8);

    std::size_t idx = end_line;
    while (idx > 0 && visible_rows.size() < static_cast<std::size_t>(lay.out_h)) {
      --idx;
      const OutputLine& item = lines_[idx];
      const std::string_view def_sgr = default_sgr_for(item.kind, allow_color_);
      auto wrapped = wrap_line(item.text, lay.out_w, def_sgr);
      for (std::size_t wi = wrapped.size(); wi-- > 0;) {
        visible_rows.emplace_back(wrapped[wi], item.kind);
        if (visible_rows.size() >= static_cast<std::size_t>(lay.out_h))
          break;
      }
    }

    // `visible_rows` is bottom-to-top; paint top-to-bottom aligned to the bottom of the pane.
    const int nvis = static_cast<int>(visible_rows.size());
    const int start_row = lay.out_h - nvis;
    for (int i = 0; i < nvis; ++i) {
      const auto& [wrow, kind] = visible_rows[static_cast<std::size_t>(nvis - 1 - i)];
      const std::string_view row_sgr =
          allow_color_ ? (wrow.starts_with_sgr ? std::string_view(wrow.start_sgr)
                                               : default_sgr_for(kind, true))
                       : std::string_view{};
      put_text(buf, lay.out_y + start_row + i, lay.out_x, lay.out_w, wrow.text, row_sgr,
               /*check_sel=*/true);
    }
  }

  // 2. Side tasks pane (when active and terminal is wide enough).
  if (lay.show_tasks) {
    const int sep_x = lay.out_w;
    for (int r = 0; r < lay.out_h; ++r) {
      ScreenCell& sep = buf.at(r, sep_x);
      sep.text = "|";
      sep.sgr = allow_color_ ? "\x1b[2m" : "";
    }
    if (lay.out_h > 0) {
      const std::string hdr = support::format(" Tasks ({}) ", tasks_.size());
      put_text(buf, 0, lay.tasks_x, lay.tasks_w, hdr, allow_color_ ? "\x1b[1;36m" : "");
      const int max_task_rows = lay.out_h - 1;
      for (int i = 0; i < max_task_rows; ++i) {
        const std::size_t ti = tasks_scroll_ + static_cast<std::size_t>(i);
        if (ti >= tasks_.size())
          break;
        const std::string row_text = format_pane_task(tasks_[ti]);
        put_text(buf, 1 + i, lay.tasks_x, lay.tasks_w, row_text,
                 tasks_[ti].cancel_requested && allow_color_ ? "\x1b[33m" : "");
      }
    }
  }

  // 3. Divider row between output and input (also displays scroll offset or Ctrl-R prompt).
  if (lay.rows >= 3) {
    for (int c = 0; c < lay.cols; ++c) {
      ScreenCell& cell = buf.at(lay.divider_y, c);
      cell.text = "-";
      cell.sgr = allow_color_ ? "\x1b[2m" : "";
    }
    if (search_active_) {
      const std::string s = support::format("(reverse-i-search)'{}': {}", search_query_,
                                            search_match_.empty() ? "(no match)" : search_match_);
      put_text(buf, lay.divider_y, 0, lay.cols, s, allow_color_ ? "\x1b[1;33m" : "");
    } else if (!status_msg_.empty()) {
      put_text(buf, lay.divider_y, 1, std::max(0, lay.cols - 2), " " + status_msg_ + " ",
               allow_color_ ? "\x1b[36m" : "");
    } else if (out_scroll_ > 0) {
      const std::string sc = support::format(" [scrolled +{} lines] ", out_scroll_);
      put_text(buf, lay.divider_y, 1, std::max(0, lay.cols - 2), sc,
               allow_color_ ? "\x1b[33m" : "");
    }
  }

  // 4. Input pane with vertical scroll tracking.
  const EditorCursorPos cur = editor.cursor_line_col();
  const auto visible_in = static_cast<std::size_t>(lay.input_h);
  if (cur.line < input_scroll_)
    input_scroll_ = cur.line;
  else if (cur.line >= input_scroll_ + visible_in)
    input_scroll_ = cur.line - visible_in + 1;
  if (ed_lines.size() <= visible_in)
    input_scroll_ = 0;

  constexpr int kPromptWidth = 4; // "... " or ">   "
  for (int r = 0; r < lay.input_h; ++r) {
    const std::size_t li = input_scroll_ + static_cast<std::size_t>(r);
    if (li >= ed_lines.size())
      break;
    const std::string_view prompt = (li == 0) ? ">   " : "... ";
    put_text(buf, lay.input_y + r, 0, std::min(kPromptWidth, lay.cols), prompt,
             allow_color_ ? "\x1b[1;34m" : "");
    const int avail = std::max(0, lay.cols - kPromptWidth);
    if (avail > 0)
      put_text(buf, lay.input_y + r, kPromptWidth, avail, ed_lines[li], "");
  }

  buf.cursor_row = lay.input_y + static_cast<int>(cur.line - input_scroll_);
  buf.cursor_col =
      std::clamp(kPromptWidth + static_cast<int>(cur.col), 0, std::max(0, lay.cols - 1));

  // 5. Bottom help bar.
  if (lay.rows >= 2) {
    std::string help;
    if (!tasks_.empty() && !lay.show_tasks)
      help += support::format("[{} tasks] ", tasks_.size());
    if (lay.cols >= 72) {
      help += "Enter:run  Alt+Enter:nl  Ctrl-R:search  Ctrl-C:cancel  Shift+drag:select";
    } else {
      help += "Enter:run Ctrl-R:find Shift+drag:copy";
    }
    for (int c = 0; c < lay.cols; ++c) {
      ScreenCell& cell = buf.at(lay.help_y, c);
      cell.text = " ";
      cell.sgr = allow_color_ ? "\x1b[7m" : "";
    }
    put_text(buf, lay.help_y, 0, lay.cols, help, allow_color_ ? "\x1b[7m" : "");
  }

  return buf;
}

FullscreenReplScreen::FullscreenReplScreen(int in_fd, int out_fd, ReplHistory& history,
                                           bool allow_color, CompletenessFn is_complete)
    : in_fd_(in_fd), out_fd_(out_fd), guard_(in_fd, out_fd), history_(history),
      is_complete_(std::move(is_complete)), tui_(allow_color), size_(query_terminal_size(out_fd)) {
  if (std::string notice = history_.take_notice(); !notice.empty())
    tui_.append_output(notice, OutputLineKind::Warning);
  last_task_poll_ = std::chrono::steady_clock::now();
  if (guard_.is_active())
    render(/*force=*/true);
}

FullscreenReplScreen::~FullscreenReplScreen() = default;

void FullscreenReplScreen::set_live_hooks(OutputDrainer drainer, TaskPoller poller,
                                          std::vector<int> extra_poll_fds) {
  drainer_ = std::move(drainer);
  task_poller_ = std::move(poller);
  child_fds_ = std::move(extra_poll_fds);
}

void FullscreenReplScreen::set_child_fds(std::vector<int> fds) {
  child_fds_ = std::move(fds);
}

void FullscreenReplScreen::set_interrupt_handler(InterruptFn fn) {
  on_interrupt_ = std::move(fn);
}

void FullscreenReplScreen::render(bool force) {
  if (!guard_.is_active())
    return;
  const auto now = std::chrono::steady_clock::now();
  if (!force && !dirty_)
    return;
  if (!force && (now - last_render_) < kFrameInterval)
    return;

  ScreenBuffer curr = tui_.compose(size_, editor_);
  const std::string diff = render_diff(prev_buf_, curr, tui_.allow_color());
  guard_.write_all(diff);
  prev_buf_ = std::move(curr);
  dirty_ = false;
  last_render_ = now;
}

void FullscreenReplScreen::handle_signals() {
  if (consume_sigtstp()) {
    guard_.suspend_for_sigtstp();
    // Process wakes here after SIGCONT resumes execution.
    guard_.resume_after_sigcont();
    size_ = query_terminal_size(out_fd_);
    prev_buf_ = ScreenBuffer{};
    dirty_ = true;
    render(/*force=*/true);
  }
  if (consume_sigcont()) {
    guard_.resume_after_sigcont();
    size_ = query_terminal_size(out_fd_);
    prev_buf_ = ScreenBuffer{};
    dirty_ = true;
    render(/*force=*/true);
  }
  if (consume_sigwinch()) {
    size_ = query_terminal_size(out_fd_);
    prev_buf_ = ScreenBuffer{};
    dirty_ = true;
    render(/*force=*/true);
  }
}

void FullscreenReplScreen::update_search_match(bool step_backward) {
  if (history_.entries().empty()) {
    search_match_idx_.reset();
    tui_.set_search_state(true, search_query_, {});
    return;
  }
  std::size_t start = history_.entries().size() - 1;
  if (step_backward && search_match_idx_.has_value()) {
    if (*search_match_idx_ == 0) {
      tui_.set_search_state(true, search_query_, history_.entries()[*search_match_idx_]);
      return;
    }
    start = *search_match_idx_ - 1;
  }
  search_match_idx_ = history_.search_backward(search_query_, start);
  std::string preview;
  if (search_match_idx_.has_value()) {
    preview = history_.entries()[*search_match_idx_];
    std::ranges::replace(preview, '\n', ' ');
  }
  tui_.set_search_state(true, search_query_, std::move(preview));
}

bool FullscreenReplScreen::handle_search_key(const KeyEvent& ev, bool& submitted,
                                             std::string& submitted_text) {
  switch (ev.key) {
  case TermKey::Escape:
  case TermKey::CtrlC:
    search_active_ = false;
    search_query_.clear();
    search_match_idx_.reset();
    tui_.set_search_state(false, {}, {});
    dirty_ = true;
    return true;
  case TermKey::CtrlR:
    update_search_match(/*step_backward=*/true);
    dirty_ = true;
    return true;
  case TermKey::Backspace:
    if (!search_query_.empty()) {
      while (!search_query_.empty() &&
             (static_cast<unsigned char>(search_query_.back()) & 0xC0U) == 0x80U) {
        search_query_.pop_back();
      }
      if (!search_query_.empty())
        search_query_.pop_back();
    }
    update_search_match(/*step_backward=*/false);
    dirty_ = true;
    return true;
  case TermKey::Enter:
    if (search_match_idx_.has_value())
      editor_.replace_all(history_.entries()[*search_match_idx_],
                          history_.entries()[*search_match_idx_].size());
    search_active_ = false;
    search_query_.clear();
    search_match_idx_.reset();
    tui_.set_search_state(false, {}, {});
    dirty_ = true;
    return true;
  default:
    // Any navigation/editing key accepts the match and continues handling the key normally.
    if (search_match_idx_.has_value())
      editor_.replace_all(history_.entries()[*search_match_idx_],
                          history_.entries()[*search_match_idx_].size());
    search_active_ = false;
    search_query_.clear();
    search_match_idx_.reset();
    tui_.set_search_state(false, {}, {});
    return handle_key(ev, submitted, submitted_text);
  }
}

bool FullscreenReplScreen::handle_key(const KeyEvent& ev, bool& submitted,
                                      std::string& submitted_text) {
  if (ev.key != TermKey::CtrlR)
    tui_.set_status_message({});

  switch (ev.key) {
  case TermKey::Enter: {
    if (ev.alt || ev.shift) {
      editor_.insert_newline();
      dirty_ = true;
      return true;
    }
    if (editor_.empty())
      return true;
    if (is_complete_ && !is_complete_(editor_.text())) {
      editor_.insert_newline();
      dirty_ = true;
      return true;
    }
    std::string line_text = editor_.text();
    (void)history_.append(line_text);
    if (std::string notice = history_.take_notice(); !notice.empty())
      tui_.append_output(notice, OutputLineKind::Warning);
    tui_.append_input_echo(line_text);
    tui_.scroll_output_to_bottom();
    active_sel_.active = false;
    tui_.clear_selection();
    editor_.clear();
    history_idx_.reset();
    history_draft_.clear();
    if (in_exec_ || submitted) {
      pending_submits_.push_back(InputLine{.text = std::move(line_text)});
    } else {
      submitted_text = std::move(line_text);
      submitted = true;
    }
    dirty_ = true;
    return true;
  }
  case TermKey::Backspace:
    editor_.backspace();
    dirty_ = true;
    return true;
  case TermKey::Delete:
    editor_.delete_forward();
    dirty_ = true;
    return true;
  case TermKey::Left:
    editor_.move_left();
    dirty_ = true;
    return true;
  case TermKey::Right:
    editor_.move_right();
    dirty_ = true;
    return true;
  case TermKey::Up:
    if (!editor_.move_up() && !history_.entries().empty()) {
      if (!history_idx_.has_value()) {
        history_draft_ = editor_.text();
        history_idx_ = history_.entries().size() - 1;
      } else if (*history_idx_ > 0) {
        --(*history_idx_);
      }
      editor_.set_from_history(history_.entries()[*history_idx_]);
    }
    dirty_ = true;
    return true;
  case TermKey::Down:
    if (!editor_.move_down() && history_idx_.has_value()) {
      if (*history_idx_ + 1 < history_.entries().size()) {
        ++(*history_idx_);
        editor_.set_from_history(history_.entries()[*history_idx_]);
      } else {
        history_idx_.reset();
        editor_.set_from_history(history_draft_);
      }
    }
    dirty_ = true;
    return true;
  case TermKey::Home:
    editor_.move_line_start();
    dirty_ = true;
    return true;
  case TermKey::End:
    editor_.move_line_end();
    dirty_ = true;
    return true;
  case TermKey::WordLeft:
    editor_.move_word_left();
    dirty_ = true;
    return true;
  case TermKey::WordRight:
    editor_.move_word_right();
    dirty_ = true;
    return true;
  case TermKey::DeleteWordLeft:
  case TermKey::CtrlW:
    editor_.delete_word_left();
    dirty_ = true;
    return true;
  case TermKey::DeleteWordRight:
    editor_.delete_word_right();
    dirty_ = true;
    return true;
  case TermKey::CtrlK:
    editor_.kill_to_line_end();
    dirty_ = true;
    return true;
  case TermKey::CtrlU:
    editor_.kill_to_line_start();
    dirty_ = true;
    return true;
  case TermKey::CtrlY:
    editor_.yank();
    dirty_ = true;
    return true;
  case TermKey::Undo:
    (void)editor_.undo();
    dirty_ = true;
    return true;
  case TermKey::Redo:
    (void)editor_.redo();
    dirty_ = true;
    return true;
  case TermKey::PageUp:
    tui_.scroll_output(std::max(1, size_.rows / 2));
    dirty_ = true;
    return true;
  case TermKey::PageDown:
    tui_.scroll_output(-std::max(1, size_.rows / 2));
    dirty_ = true;
    return true;
  case TermKey::Tab:
    editor_.insert_text("    ");
    dirty_ = true;
    return true;
  case TermKey::CtrlL:
    prev_buf_ = ScreenBuffer{};
    dirty_ = true;
    render(/*force=*/true);
    return true;
  case TermKey::CtrlR:
    search_active_ = true;
    search_query_.clear();
    search_match_idx_.reset();
    update_search_match(/*step_backward=*/false);
    dirty_ = true;
    return true;
  case TermKey::CtrlC:
    if (in_exec_) {
      pending_submits_.clear();
      if (on_interrupt_)
        on_interrupt_();
      return true;
    }
    editor_.clear();
    history_idx_.reset();
    active_sel_.active = false;
    tui_.clear_selection();
    tui_.set_status_message("use @quit or Ctrl-D to exit");
    dirty_ = true;
    return true;
  case TermKey::CtrlD:
    if (editor_.empty() && !in_exec_) {
      eof_requested_ = true;
      return true;
    }
    editor_.delete_forward();
    dirty_ = true;
    return true;
  case TermKey::CtrlZ:
    guard_.suspend_for_sigtstp();
    guard_.resume_after_sigcont();
    size_ = query_terminal_size(out_fd_);
    prev_buf_ = ScreenBuffer{};
    dirty_ = true;
    render(/*force=*/true);
    return true;
  case TermKey::Escape:
    active_sel_.active = false;
    tui_.clear_selection();
    dirty_ = true;
    return true;
  }
  return false;
}

void FullscreenReplScreen::handle_mouse(const MouseEvent& ev) {
  const PaneLayout lay = tui_.compute_layout(size_, editor_.lines().size());
  if (ev.kind == MouseKind::WheelUp || ev.kind == MouseKind::WheelDown) {
    const int delta = (ev.kind == MouseKind::WheelUp) ? 3 : -3;
    if (lay.show_tasks && ev.col >= lay.tasks_x && ev.row < lay.out_h)
      tui_.scroll_tasks(delta);
    else
      tui_.scroll_output(delta);
    dirty_ = true;
    return;
  }

  if (ev.kind == MouseKind::Press && ev.button == 0) {
    if (ev.row >= lay.input_y && ev.row < lay.input_y + lay.input_h) {
      tui_.clear_selection();
      const std::size_t line_idx =
          tui_.input_scroll() + static_cast<std::size_t>(ev.row - lay.input_y);
      const std::size_t col_in_text = static_cast<std::size_t>(std::max(0, ev.col - 4));
      editor_.set_cursor_line_col(line_idx, col_in_text);
      dirty_ = true;
      return;
    }
    if (ev.row >= lay.out_y && ev.row < lay.out_y + lay.out_h && ev.col < lay.out_w) {
      active_sel_ = SelectionRange{
          .anchor_row = ev.row,
          .anchor_col = ev.col,
          .end_row = ev.row,
          .end_col = ev.col,
          .active = true,
      };
      tui_.set_selection(active_sel_);
      dirty_ = true;
    }
    return;
  }

  if (ev.kind == MouseKind::Drag && ev.button == 0) {
    if (active_sel_.active && ev.row >= lay.out_y && ev.row < lay.out_y + lay.out_h) {
      active_sel_.end_row = ev.row;
      active_sel_.end_col = std::clamp(ev.col, 0, std::max(0, lay.out_w - 1));
      tui_.set_selection(active_sel_);
      dirty_ = true;
    }
    return;
  }

  if (ev.kind == MouseKind::Release && ev.button == 0) {
    if (active_sel_.active) {
      const bool is_click_only = (active_sel_.anchor_row == active_sel_.end_row &&
                                  active_sel_.anchor_col == active_sel_.end_col);
      if (is_click_only) {
        active_sel_.active = false;
        tui_.clear_selection();
      } else {
        const std::string selected = tui_.extract_selected_text(prev_buf_);
        if (!selected.empty()) {
          guard_.write_all(format_osc52_copy(selected));
          tui_.set_status_message(support::format("copied {} bytes", selected.size()));
        }
      }
    }
    dirty_ = true;
  }
}

bool FullscreenReplScreen::handle_event(const TermEvent& ev, bool& submitted,
                                        std::string& submitted_text) {
  if (const auto* ch = std::get_if<CharEvent>(&ev)) {
    if (search_active_) {
      search_query_.append(ch->text);
      update_search_match(/*step_backward=*/false);
    } else {
      editor_.insert_text(ch->text);
      tui_.set_status_message({});
    }
    dirty_ = true;
    return true;
  }
  if (const auto* paste = std::get_if<PasteEvent>(&ev)) {
    if (search_active_) {
      search_query_.append(paste->text);
      update_search_match(/*step_backward=*/false);
    } else {
      editor_.insert_paste(paste->text);
      tui_.set_status_message({});
    }
    dirty_ = true;
    return true;
  }
  if (const auto* key = std::get_if<KeyEvent>(&ev)) {
    if (search_active_)
      return handle_search_key(*key, submitted, submitted_text);
    return handle_key(*key, submitted, submitted_text);
  }
  if (const auto* mouse = std::get_if<MouseEvent>(&ev)) {
    handle_mouse(*mouse);
    return true;
  }
  return false;
}

void FullscreenReplScreen::read_and_process_input(bool& submitted, std::string& submitted_text,
                                                  bool is_hup) {
  char raw[4096];
  const ssize_t n = ::read(in_fd_, raw, sizeof(raw));
  if (n == 0) {
    // With `VMIN = 0, VTIME = 0`, `read()` returns 0 whenever no bytes are queued on a TTY; treat
    // only an actual hangup (`POLLHUP`) as EOF.
    if (is_hup)
      eof_requested_ = true;
    return;
  }
  if (n < 0)
    return;
  const auto events = decoder_.feed(std::string_view(raw, static_cast<std::size_t>(n)));
  for (const TermEvent& ev : events) {
    (void)handle_event(ev, submitted, submitted_text);
    if (eof_requested_)
      break;
  }
}

void FullscreenReplScreen::poll_input_during_exec(bool input_readable, bool input_hup) {
  if (!guard_.is_active())
    return;
  in_exec_ = true;
  handle_signals();
  if (input_readable || input_hup) {
    bool dummy_submitted = false;
    std::string dummy_text;
    read_and_process_input(dummy_submitted, dummy_text, input_hup && !input_readable);
  }
  render(/*force=*/false);
  in_exec_ = false;
}

std::optional<InputLine> FullscreenReplScreen::read_line(bool /*continuation*/) {
  if (!guard_.is_active())
    return std::nullopt;
  if (!pending_submits_.empty()) {
    InputLine out = std::move(pending_submits_.front());
    pending_submits_.pop_front();
    return out;
  }
  if (eof_requested_)
    return std::nullopt;

  in_exec_ = false;
  tui_.finish_partial_line();
  dirty_ = true;
  render(/*force=*/true);

  bool submitted = false;
  std::string submitted_text;
  while (!submitted && !eof_requested_) {
    handle_signals();
    if (dirty_)
      render(/*force=*/true);

    std::vector<pollfd> pfds;
    pfds.push_back(pollfd{.fd = in_fd_, .events = POLLIN, .revents = 0});
    for (int fd : child_fds_) {
      if (fd >= 0)
        pfds.push_back(pollfd{.fd = fd, .events = POLLIN, .revents = 0});
    }

    int timeout_ms = decoder_.has_pending_escape() ? 50 : 200;
    const int pr = ::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), timeout_ms);
    if (pr < 0) {
      if (errno == EINTR) {
        handle_signals();
        continue;
      }
      break;
    }

    if (pr == 0 && decoder_.has_pending_escape()) {
      if (auto esc = decoder_.flush_pending_escape())
        (void)handle_event(*esc, submitted, submitted_text);
    }

    if ((pfds[0].revents & (POLLIN | POLLHUP)) != 0) {
      const bool readable = (pfds[0].revents & POLLIN) != 0;
      const bool hup = (pfds[0].revents & POLLHUP) != 0;
      if (readable)
        read_and_process_input(submitted, submitted_text, hup);
      else if (hup)
        eof_requested_ = true;
    }

    bool child_ready = false;
    for (std::size_t i = 1; i < pfds.size(); ++i) {
      if ((pfds[i].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        child_ready = true;
        break;
      }
    }
    if (child_ready && drainer_)
      drainer_();

    const auto now = std::chrono::steady_clock::now();
    if (task_poller_ && (now - last_task_poll_) >= kTaskPollInterval) {
      last_task_poll_ = now;
      auto next_tasks = task_poller_();
      if (next_tasks.size() != tui_.tasks().size() || !next_tasks.empty()) {
        tui_.set_tasks(std::move(next_tasks));
        dirty_ = true;
      }
    }

    if (dirty_)
      render(/*force=*/false);
  }

  if (eof_requested_)
    return std::nullopt;
  return InputLine{.text = std::move(submitted_text)};
}

void FullscreenReplScreen::emit(const ReplEvent& event) {
  std::visit(
      [this](const auto& ev) {
        using T = std::decay_t<decltype(ev)>;
        if constexpr (std::is_same_v<T, ResultEvent>) {
          tui_.finish_partial_line();
          tui_.append_output(ev.value + " : " + ev.type + "\n", OutputLineKind::Result);
        } else if constexpr (std::is_same_v<T, ProgramOutputEvent>) {
          tui_.append_output(ev.text,
                             ev.is_stderr ? OutputLineKind::Stderr : OutputLineKind::Stdout);
        } else if constexpr (std::is_same_v<T, DiagnosticEvent>) {
          tui_.finish_partial_line();
          tui_.append_output(ev.rendered,
                             ev.is_error ? OutputLineKind::Error : OutputLineKind::Warning);
        } else if constexpr (std::is_same_v<T, TaskEvent>) {
          tui_.finish_partial_line();
          tui_.append_output(ev.summary + "\n", OutputLineKind::Notice);
        } else if constexpr (std::is_same_v<T, NoticeEvent>) {
          tui_.finish_partial_line();
          tui_.append_output(ev.text, OutputLineKind::Notice);
        }
      },
      event);
  dirty_ = true;
  render(/*force=*/false);
}

} // namespace tulia::driver::repl
