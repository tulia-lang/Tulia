/// @file
/// @brief Implementation of the multi-line UTF-8 REPL editor.

#include "repl_editor.hpp"

#include "repl_term.hpp"

#include <algorithm>
#include <cctype>

namespace tulia::driver::repl {

namespace {

constexpr std::size_t kMaxUndoDepth = 500;

/// @brief Returns `true` when @p byte is a UTF-8 continuation byte (`10xxxxxx`).
bool is_utf8_cont(char byte) noexcept {
  return (static_cast<unsigned char>(byte) & 0xC0U) == 0x80U;
}

/// @brief Returns `true` when @p c is part of an identifier/word token.
bool is_word_byte(unsigned char c) noexcept {
  return std::isalnum(c) != 0 || c == '_' || c >= 0x80U;
}

} // namespace

std::vector<std::string_view> ReplEditor::lines() const {
  std::vector<std::string_view> out;
  std::size_t pos = 0;
  while (true) {
    const std::size_t nl = text_.find('\n', pos);
    if (nl == std::string::npos) {
      out.emplace_back(text_.data() + pos, text_.size() - pos);
      break;
    }
    out.emplace_back(text_.data() + pos, nl - pos);
    pos = nl + 1;
  }
  return out;
}

EditorCursorPos ReplEditor::cursor_line_col() const noexcept {
  std::size_t line = 0;
  std::size_t line_start = 0;
  for (std::size_t i = 0; i < cursor_; ++i) {
    if (text_[i] == '\n') {
      ++line;
      line_start = i + 1;
    }
  }
  const std::string_view before_cursor(text_.data() + line_start, cursor_ - line_start);
  return EditorCursorPos{.line = line, .col = display_width(before_cursor)};
}

void ReplEditor::set_cursor_line_col(std::size_t target_line, std::size_t display_col) noexcept {
  has_preferred_col_ = false;
  std::size_t cur_line = 0;
  std::size_t pos = 0;
  while (cur_line < target_line) {
    const std::size_t nl = text_.find('\n', pos);
    if (nl == std::string::npos)
      break;
    pos = nl + 1;
    ++cur_line;
  }
  const std::size_t end = line_end_of(pos);
  std::size_t col = 0;
  while (pos < end) {
    const DecodedUtf8 d = decode_utf8_one(std::string_view(text_).substr(pos, end - pos));
    const auto w = static_cast<std::size_t>(char_display_width(d.cp));
    if (col + w > display_col)
      break;
    col += w;
    pos += d.bytes;
  }
  cursor_ = pos;
}

void ReplEditor::replace_all(std::string_view new_text, std::size_t new_cursor) {
  push_undo(EditKind::Other);
  text_.assign(new_text);
  cursor_ = clamp_boundary(new_cursor);
  has_preferred_col_ = false;
}

void ReplEditor::set_from_history(std::string_view new_text) {
  text_.assign(new_text);
  cursor_ = text_.size();
  has_preferred_col_ = false;
  last_edit_ = EditKind::None;
}

void ReplEditor::clear() {
  text_.clear();
  cursor_ = 0;
  preferred_col_ = 0;
  has_preferred_col_ = false;
  undo_stack_.clear();
  redo_stack_.clear();
  last_edit_ = EditKind::None;
}

void ReplEditor::insert_text(std::string_view utf8) {
  if (utf8.empty())
    return;
  const bool is_space = (utf8.size() == 1 && (utf8[0] == ' ' || utf8[0] == '\t'));
  push_undo(is_space ? EditKind::Other : EditKind::Typing);
  text_.insert(cursor_, utf8);
  cursor_ += utf8.size();
  has_preferred_col_ = false;
}

void ReplEditor::insert_paste(std::string_view pasted) {
  if (pasted.empty())
    return;
  push_undo(EditKind::Other);
  text_.insert(cursor_, pasted);
  cursor_ += pasted.size();
  has_preferred_col_ = false;
}

void ReplEditor::insert_newline() {
  push_undo(EditKind::Other);
  text_.insert(cursor_, 1, '\n');
  ++cursor_;
  has_preferred_col_ = false;
}

void ReplEditor::backspace() {
  if (cursor_ == 0)
    return;
  push_undo(EditKind::Deleting);
  const std::size_t prev = prev_char_boundary(cursor_);
  text_.erase(prev, cursor_ - prev);
  cursor_ = prev;
  has_preferred_col_ = false;
}

void ReplEditor::delete_forward() {
  if (cursor_ >= text_.size())
    return;
  push_undo(EditKind::Deleting);
  const std::size_t next = next_char_boundary(cursor_);
  text_.erase(cursor_, next - cursor_);
  has_preferred_col_ = false;
}

void ReplEditor::delete_word_left() {
  if (cursor_ == 0)
    return;
  push_undo(EditKind::Other);
  std::size_t start = cursor_;
  while (start > 0 && !is_word_byte(static_cast<unsigned char>(text_[start - 1])))
    start = prev_char_boundary(start);
  while (start > 0 && is_word_byte(static_cast<unsigned char>(text_[start - 1])))
    start = prev_char_boundary(start);
  kill_buf_ = text_.substr(start, cursor_ - start);
  text_.erase(start, cursor_ - start);
  cursor_ = start;
  has_preferred_col_ = false;
}

void ReplEditor::delete_word_right() {
  if (cursor_ >= text_.size())
    return;
  push_undo(EditKind::Other);
  std::size_t end = cursor_;
  while (end < text_.size() && !is_word_byte(static_cast<unsigned char>(text_[end])))
    end = next_char_boundary(end);
  while (end < text_.size() && is_word_byte(static_cast<unsigned char>(text_[end])))
    end = next_char_boundary(end);
  kill_buf_ = text_.substr(cursor_, end - cursor_);
  text_.erase(cursor_, end - cursor_);
  has_preferred_col_ = false;
}

void ReplEditor::kill_to_line_end() {
  if (cursor_ >= text_.size())
    return;
  push_undo(EditKind::Other);
  std::size_t end = line_end_of(cursor_);
  if (end == cursor_ && end < text_.size())
    end += 1; // At EOL: join with next line.
  kill_buf_ = text_.substr(cursor_, end - cursor_);
  text_.erase(cursor_, end - cursor_);
  has_preferred_col_ = false;
}

void ReplEditor::kill_to_line_start() {
  const std::size_t start = line_start_of(cursor_);
  if (start == cursor_)
    return;
  push_undo(EditKind::Other);
  kill_buf_ = text_.substr(start, cursor_ - start);
  text_.erase(start, cursor_ - start);
  cursor_ = start;
  has_preferred_col_ = false;
}

void ReplEditor::yank() {
  if (kill_buf_.empty())
    return;
  push_undo(EditKind::Other);
  text_.insert(cursor_, kill_buf_);
  cursor_ += kill_buf_.size();
  has_preferred_col_ = false;
}

void ReplEditor::move_left() noexcept {
  cursor_ = prev_char_boundary(cursor_);
  has_preferred_col_ = false;
}

void ReplEditor::move_right() noexcept {
  cursor_ = next_char_boundary(cursor_);
  has_preferred_col_ = false;
}

bool ReplEditor::move_up() noexcept {
  const auto cur = cursor_line_col();
  if (cur.line == 0)
    return false;
  if (!has_preferred_col_) {
    preferred_col_ = cur.col;
    has_preferred_col_ = true;
  }
  const std::size_t keep_col = preferred_col_;
  set_cursor_line_col(cur.line - 1, keep_col);
  preferred_col_ = keep_col;
  has_preferred_col_ = true;
  return true;
}

bool ReplEditor::move_down() noexcept {
  const auto cur = cursor_line_col();
  const std::size_t total_lines =
      static_cast<std::size_t>(std::count(text_.begin(), text_.end(), '\n')) + 1;
  if (cur.line + 1 >= total_lines)
    return false;
  if (!has_preferred_col_) {
    preferred_col_ = cur.col;
    has_preferred_col_ = true;
  }
  const std::size_t keep_col = preferred_col_;
  set_cursor_line_col(cur.line + 1, keep_col);
  preferred_col_ = keep_col;
  has_preferred_col_ = true;
  return true;
}

void ReplEditor::move_line_start() noexcept {
  cursor_ = line_start_of(cursor_);
  has_preferred_col_ = false;
}

void ReplEditor::move_line_end() noexcept {
  cursor_ = line_end_of(cursor_);
  has_preferred_col_ = false;
}

void ReplEditor::move_word_left() noexcept {
  while (cursor_ > 0 && !is_word_byte(static_cast<unsigned char>(text_[cursor_ - 1])))
    cursor_ = prev_char_boundary(cursor_);
  while (cursor_ > 0 && is_word_byte(static_cast<unsigned char>(text_[cursor_ - 1])))
    cursor_ = prev_char_boundary(cursor_);
  has_preferred_col_ = false;
}

void ReplEditor::move_word_right() noexcept {
  while (cursor_ < text_.size() && !is_word_byte(static_cast<unsigned char>(text_[cursor_])))
    cursor_ = next_char_boundary(cursor_);
  while (cursor_ < text_.size() && is_word_byte(static_cast<unsigned char>(text_[cursor_])))
    cursor_ = next_char_boundary(cursor_);
  has_preferred_col_ = false;
}

bool ReplEditor::undo() {
  if (undo_stack_.empty())
    return false;
  redo_stack_.push_back(Snapshot{.text = text_, .cursor = cursor_});
  Snapshot snap = std::move(undo_stack_.back());
  undo_stack_.pop_back();
  text_ = std::move(snap.text);
  cursor_ = std::min(snap.cursor, text_.size());
  has_preferred_col_ = false;
  last_edit_ = EditKind::None;
  return true;
}

bool ReplEditor::redo() {
  if (redo_stack_.empty())
    return false;
  undo_stack_.push_back(Snapshot{.text = text_, .cursor = cursor_});
  Snapshot snap = std::move(redo_stack_.back());
  redo_stack_.pop_back();
  text_ = std::move(snap.text);
  cursor_ = std::min(snap.cursor, text_.size());
  has_preferred_col_ = false;
  last_edit_ = EditKind::None;
  return true;
}

void ReplEditor::push_undo(EditKind kind) {
  redo_stack_.clear();
  if (kind != EditKind::Other && kind == last_edit_ && !undo_stack_.empty())
    return;
  undo_stack_.push_back(Snapshot{.text = text_, .cursor = cursor_});
  if (undo_stack_.size() > kMaxUndoDepth)
    undo_stack_.erase(undo_stack_.begin());
  last_edit_ = kind;
}

std::size_t ReplEditor::prev_char_boundary(std::size_t pos) const noexcept {
  if (pos == 0)
    return 0;
  --pos;
  while (pos > 0 && is_utf8_cont(text_[pos]))
    --pos;
  return pos;
}

std::size_t ReplEditor::next_char_boundary(std::size_t pos) const noexcept {
  if (pos >= text_.size())
    return text_.size();
  ++pos;
  while (pos < text_.size() && is_utf8_cont(text_[pos]))
    ++pos;
  return pos;
}

std::size_t ReplEditor::clamp_boundary(std::size_t pos) const noexcept {
  pos = std::min(pos, text_.size());
  while (pos > 0 && pos < text_.size() && is_utf8_cont(text_[pos]))
    --pos;
  return pos;
}

std::size_t ReplEditor::line_start_of(std::size_t pos) const noexcept {
  const std::size_t nl = text_.rfind('\n', pos == 0 ? 0 : pos - 1);
  if (pos == 0 || nl == std::string::npos)
    return 0;
  return nl + 1;
}

std::size_t ReplEditor::line_end_of(std::size_t pos) const noexcept {
  const std::size_t nl = text_.find('\n', pos);
  return nl == std::string::npos ? text_.size() : nl;
}

} // namespace tulia::driver::repl
