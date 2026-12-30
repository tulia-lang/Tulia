/// @file
/// @brief Multi-line interactive input editor with UTF-8 cursor movement, undo/redo, and word
///        editing for the REPL.

#ifndef TULIA_LIB_DRIVER_REPL_EDITOR_HPP
#define TULIA_LIB_DRIVER_REPL_EDITOR_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tulia::driver::repl {

/// @brief 0-based logical line and terminal cell column position within the editor buffer.
struct EditorCursorPos {
  std::size_t line = 0; ///< 0-based logical line index.
  std::size_t col = 0;  ///< 0-based display column in terminal cells.
};

/// @brief Multi-line UTF-8 text editor backing the REPL input pane.
class ReplEditor {
public:
  /// @brief Returns the full UTF-8 input text.
  /// @return Buffer text.
  [[nodiscard]] const std::string& text() const noexcept {
    return text_;
  }

  /// @brief Returns the current cursor byte offset within `text()`.
  /// @return Byte offset on a UTF-8 code-point boundary.
  [[nodiscard]] std::size_t cursor() const noexcept {
    return cursor_;
  }

  /// @brief Returns `true` when the editor buffer is empty.
  /// @return Empty flag.
  [[nodiscard]] bool empty() const noexcept {
    return text_.empty();
  }

  /// @brief Splits the current buffer into logical lines (always at least one element).
  /// @return Line views without trailing `\n`.
  [[nodiscard]] std::vector<std::string_view> lines() const;

  /// @brief Computes the current cursor's logical line index and display column.
  /// @return Line and column position.
  [[nodiscard]] EditorCursorPos cursor_line_col() const noexcept;

  /// @brief Moves the cursor to the given 0-based logical line and display column (for mouse
  ///        click placement).
  /// @param line Target logical line index (clamped to valid range).
  /// @param display_col Target display column in terminal cells.
  void set_cursor_line_col(std::size_t line, std::size_t display_col) noexcept;

  /// @brief Replaces the entire buffer and cursor position (recording undo state).
  /// @param new_text Replacement UTF-8 text.
  /// @param new_cursor Desired byte offset (clamped to valid UTF-8 boundary).
  void replace_all(std::string_view new_text, std::size_t new_cursor);

  /// @brief Replaces the buffer without adding an undo snapshot (used for history browsing).
  /// @param new_text Replacement text.
  void set_from_history(std::string_view new_text);

  /// @brief Clears the buffer and resets cursor/undo state for the next prompt.
  void clear();

  /// @brief Inserts a single UTF-8 character or short text run at the cursor.
  /// @param utf8 UTF-8 bytes to insert.
  void insert_text(std::string_view utf8);

  /// @brief Inserts a pasted multi-line block as a single undoable edit without executing.
  /// @param pasted Normalized pasted text.
  void insert_paste(std::string_view pasted);

  /// @brief Inserts a newline at the cursor.
  void insert_newline();

  /// @brief Deletes the UTF-8 character immediately before the cursor.
  void backspace();

  /// @brief Deletes the UTF-8 character at the cursor.
  void delete_forward();

  /// @brief Deletes the word immediately before the cursor (storing it in the kill buffer).
  void delete_word_left();

  /// @brief Deletes the word immediately after the cursor (storing it in the kill buffer).
  void delete_word_right();

  /// @brief Kills text from the cursor to the end of the current logical line.
  void kill_to_line_end();

  /// @brief Kills text from the start of the current logical line to the cursor.
  void kill_to_line_start();

  /// @brief Inserts the most recently killed text at the cursor.
  void yank();

  /// @brief Moves cursor one UTF-8 character left.
  void move_left() noexcept;

  /// @brief Moves cursor one UTF-8 character right.
  void move_right() noexcept;

  /// @brief Moves cursor one logical line up, returning `false` if already on line 0.
  /// @return `true` if moved within the buffer, `false` if at the top line (history trigger).
  [[nodiscard]] bool move_up() noexcept;

  /// @brief Moves cursor one logical line down, returning `false` if already on the last line.
  /// @return `true` if moved within the buffer, `false` if at the bottom line (history trigger).
  [[nodiscard]] bool move_down() noexcept;

  /// @brief Moves cursor to the start of the current logical line.
  void move_line_start() noexcept;

  /// @brief Moves cursor to the end of the current logical line.
  void move_line_end() noexcept;

  /// @brief Moves cursor one word left.
  void move_word_left() noexcept;

  /// @brief Moves cursor one word right.
  void move_word_right() noexcept;

  /// @brief Undoes the last edit.
  /// @return `true` if an undo snapshot was restored.
  bool undo();

  /// @brief Redoes the last undone edit.
  /// @return `true` if a redo snapshot was restored.
  bool redo();

private:
  struct Snapshot {
    std::string text;
    std::size_t cursor = 0;
  };

  enum class EditKind : std::uint8_t {
    None,
    Typing,
    Deleting,
    Other,
  };

  std::string text_;
  std::size_t cursor_ = 0;
  std::size_t preferred_col_ = 0;
  bool has_preferred_col_ = false;
  std::string kill_buf_;
  std::vector<Snapshot> undo_stack_;
  std::vector<Snapshot> redo_stack_;
  EditKind last_edit_ = EditKind::None;

  void push_undo(EditKind kind);
  [[nodiscard]] std::size_t prev_char_boundary(std::size_t pos) const noexcept;
  [[nodiscard]] std::size_t next_char_boundary(std::size_t pos) const noexcept;
  [[nodiscard]] std::size_t clamp_boundary(std::size_t pos) const noexcept;
  [[nodiscard]] std::size_t line_start_of(std::size_t pos) const noexcept;
  [[nodiscard]] std::size_t line_end_of(std::size_t pos) const noexcept;
};

} // namespace tulia::driver::repl

#endif // TULIA_LIB_DRIVER_REPL_EDITOR_HPP
