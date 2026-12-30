/// @file
/// @brief Low-level terminal utilities: UTF-8 cell width, ANSI sanitizer, input decoder, OSC 52
///        clipboard encoding, and signal-safe raw terminal management.

#ifndef TULIA_LIB_DRIVER_REPL_TERM_HPP
#define TULIA_LIB_DRIVER_REPL_TERM_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace tulia::driver::repl {

/// @brief Terminal viewport dimensions in character cells.
struct TermSize {
  int cols = 80; ///< Width in columns (minimum clamped to 1).
  int rows = 24; ///< Height in rows (minimum clamped to 1).
};

/// @brief Decoded Unicode scalar value and consumed UTF-8 byte count.
struct DecodedUtf8 {
  char32_t cp = 0;       ///< Decoded code point, or U+FFFD on invalid input.
  std::size_t bytes = 1; ///< Number of bytes consumed (always >= 1 when input is non-empty).
};

/// @brief Decodes one UTF-8 scalar value from @p text.
/// @param text Non-empty UTF-8 slice.
/// @return Decoded code point and byte length consumed.
[[nodiscard]] DecodedUtf8 decode_utf8_one(std::string_view text) noexcept;

/// @brief Returns the terminal cell width (`0`, `1`, or `2`) of Unicode code point @p cp.
/// @param cp Unicode scalar value.
/// @return Display width in terminal columns.
[[nodiscard]] int char_display_width(char32_t cp) noexcept;

/// @brief Returns the total terminal cell width of UTF-8 @p text, skipping valid SGR sequences.
/// @param text UTF-8 text (may contain SGR `\x1b[...m` sequences).
/// @return Total display width in columns.
[[nodiscard]] std::size_t display_width(std::string_view text) noexcept;

/// @brief Removes all SGR (`\x1b[...m`) escape sequences from @p text.
/// @param text Input string possibly containing SGR escapes.
/// @return Plain text with SGR sequences removed.
[[nodiscard]] std::string strip_sgr(std::string_view text);

/// @brief Encodes raw bytes as standard Base64 (used for OSC 52 clipboard writes).
/// @param data Input bytes.
/// @return Base64-encoded ASCII string.
[[nodiscard]] std::string encode_base64(std::string_view data);

/// @brief Formats an OSC 52 clipboard copy sequence for @p text.
/// @param text Plain UTF-8 text to place on the clipboard.
/// @return Escape sequence ready to write to the terminal.
[[nodiscard]] std::string format_osc52_copy(std::string_view text);

/// @brief Streaming ANSI output sanitizer allowing only safe SGR sequences.
///
/// Escapes or strips all non-SGR escape sequences (CSI cursor moves, OSC/OSC 52, DCS, SOS, PM,
/// APC) and control characters (`\r`, `\b`, C0, DEL) visibly so program output cannot corrupt the
/// full-screen terminal UI or spoof clipboard writes. Incomplete sequences split across chunk
/// boundaries are buffered until completed or flushed.
class OutputSanitizer {
public:
  /// @brief Sanitizes @p chunk, preserving safe SGR sequences only when @p allow_color is `true`.
  /// @param chunk Raw bytes emitted by user code.
  /// @param allow_color Whether safe `\x1b[...m` SGR sequences are kept or stripped.
  /// @return Sanitized UTF-8 output safe to store and display inside the output pane.
  [[nodiscard]] std::string sanitize(std::string_view chunk, bool allow_color);

  /// @brief Flushes any buffered trailing `\r` or incomplete escape sequence visibly.
  /// @return Remaining sanitized text (empty when no partial sequence is buffered).
  [[nodiscard]] std::string flush();

private:
  enum class State : std::uint8_t {
    Normal,
    PendingCr,
    Esc,
    Csi,
    Osc,
    OscEsc,
    StringSeq,
    StringEsc,
  };

  State state_ = State::Normal;
  std::string seq_buf_;
  std::string pending_utf8_;
  char string_kind_ = 0;

  void emit_visible_seq(std::string& out, std::string_view prefix, std::string_view body);
};

/// @brief Logical non-character keys decoded from terminal input.
enum class TermKey : std::uint8_t {
  Enter,
  Backspace,
  Delete,
  Left,
  Right,
  Up,
  Down,
  Home,
  End,
  PageUp,
  PageDown,
  Tab,
  Escape,
  CtrlC,
  CtrlD,
  CtrlK,
  CtrlL,
  CtrlR,
  CtrlU,
  CtrlW,
  CtrlY,
  CtrlZ,
  Undo,
  Redo,
  WordLeft,
  WordRight,
  DeleteWordLeft,
  DeleteWordRight,
};

/// @brief Decoded key press event.
struct KeyEvent {
  TermKey key = TermKey::Enter; ///< Logical key.
  bool alt = false;             ///< Alt/Meta modifier held.
  bool ctrl = false;            ///< Control modifier held.
  bool shift = false;           ///< Shift modifier held.
};

/// @brief Decoded printable UTF-8 text input event.
struct CharEvent {
  std::string text; ///< One UTF-8 scalar value.
};

/// @brief Decoded bracketed-paste payload (inserted without executing line by line).
struct PasteEvent {
  std::string text; ///< Pasted text with line endings normalized to `\n`.
};

/// @brief Mouse action classification.
enum class MouseKind : std::uint8_t {
  Press,
  Release,
  Drag,
  WheelUp,
  WheelDown,
};

/// @brief Decoded SGR mouse event with 0-based cell coordinates.
struct MouseEvent {
  MouseKind kind = MouseKind::Press; ///< Action kind.
  int col = 0;                       ///< 0-based column.
  int row = 0;                       ///< 0-based row.
  int button = 0;                    ///< Button number (0=left, 1=middle, 2=right).
  bool shift = false;                ///< Shift modifier held.
};

/// @brief Unified decoded terminal input event.
using TermEvent = std::variant<KeyEvent, CharEvent, PasteEvent, MouseEvent>;

/// @brief Incremental terminal input decoder supporting UTF-8, CSI u, modifyOtherKeys, bracketed
///        paste, and SGR mouse events.
class InputDecoder {
public:
  /// @brief Feeds raw bytes from stdin and emits all complete decoded events.
  /// @param bytes Raw bytes read from terminal input.
  /// @return Vector of decoded events (empty if only partial sequences arrived).
  [[nodiscard]] std::vector<TermEvent> feed(std::string_view bytes);

  /// @brief Returns `true` when an escape sequence prefix is currently buffered awaiting more data.
  /// @return Whether the caller should wait briefly before flushing a lone `Escape`.
  [[nodiscard]] bool has_pending_escape() const noexcept;

  /// @brief Flushes a lone buffered `\x1b` as `TermKey::Escape` when no follow-up bytes arrive.
  /// @return Decoded event if a lone escape was pending, else `std::nullopt`.
  [[nodiscard]] std::optional<TermEvent> flush_pending_escape();

private:
  std::string buf_;
  bool in_paste_ = false;
  std::string paste_buf_;

  std::optional<std::size_t> try_decode_one(std::vector<TermEvent>& out);
  void decode_csi(std::string_view params, char final_byte, std::vector<TermEvent>& out);
  void decode_sgr_mouse(std::string_view params, char final_byte, std::vector<TermEvent>& out);
};

/// @brief Queries the current terminal dimensions for @p fd, falling back to `80x24`.
/// @param fd TTY file descriptor.
/// @return Current TermSize clamped to at least `1x1`.
[[nodiscard]] TermSize query_terminal_size(int fd) noexcept;

/// @brief Returns `true` if `SIGWINCH` arrived since the last check (and clears the flag).
/// @return Whether a terminal resize occurred.
[[nodiscard]] bool consume_sigwinch() noexcept;

/// @brief Returns `true` if `SIGCONT` arrived since the last check (and clears the flag).
/// @return Whether the process was resumed from suspend.
[[nodiscard]] bool consume_sigcont() noexcept;

/// @brief Returns `true` if `SIGTSTP` arrived since the last check (and clears the flag).
/// @return Whether the process should suspend.
[[nodiscard]] bool consume_sigtstp() noexcept;

/// @brief RAII manager for raw mode, alternate screen, mouse tracking, bracketed paste, and
///        signal-safe restoration across exits, crashes, `SIGTERM`, and `SIGTSTP`/`SIGCONT`.
class RawTerminalGuard {
public:
  /// @brief Enters raw full-screen terminal mode on @p in_fd / @p out_fd.
  /// @param in_fd Terminal input descriptor (usually `STDIN_FILENO`).
  /// @param out_fd Terminal output descriptor (usually `STDOUT_FILENO`).
  RawTerminalGuard(int in_fd, int out_fd);

  /// @brief Restores original terminal state, normal screen, cursor, mouse, and paste modes.
  ~RawTerminalGuard();

  RawTerminalGuard(const RawTerminalGuard&) = delete;
  RawTerminalGuard& operator=(const RawTerminalGuard&) = delete;

  /// @brief Returns `true` when raw full-screen mode was successfully activated.
  /// @return Active flag.
  [[nodiscard]] bool is_active() const noexcept {
    return active_;
  }

  /// @brief Temporarily restores normal terminal state, raises default `SIGTSTP`, and prepares for
  ///        resumption on `SIGCONT`.
  void suspend_for_sigtstp();

  /// @brief Re-enters raw alternate-screen mode after `SIGCONT`.
  void resume_after_sigcont();

  /// @brief Writes @p bytes reliably to the terminal output descriptor.
  /// @param bytes Escaped/rendered bytes to emit.
  void write_all(std::string_view bytes) const noexcept;

private:
  int in_fd_ = -1;
  int out_fd_ = -1;
  bool active_ = false;
  bool suspended_ = false;

  void enter_modes() const noexcept;
  void leave_modes() const noexcept;
};

} // namespace tulia::driver::repl

#endif // TULIA_LIB_DRIVER_REPL_TERM_HPP
