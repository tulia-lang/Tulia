/// @file
/// @brief Implementation of UTF-8 cell widths, ANSI output sanitizer, input decoder, OSC 52
///        clipboard helper, and signal-safe raw terminal restoration.

#include "repl_term.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <cstring>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace tulia::driver::repl {

namespace {

constexpr std::string_view kEnterSeq =
    "\x1b[?1049h\x1b[?2004h\x1b[?1000h\x1b[?1002h\x1b[?1006h\x1b[>1u\x1b[2J\x1b[H";
constexpr std::string_view kLeaveSeq =
    "\x1b[0m\x1b[<u\x1b[?1006l\x1b[?1002l\x1b[?1000l\x1b[?2004l\x1b[?25h\x1b[?1049l";

constexpr std::size_t kMaxSgrLen = 64;
constexpr std::size_t kMaxCsiLen = 128;
constexpr std::size_t kMaxStringSeqLen = 512;

std::atomic<bool> g_term_active{false};
std::atomic<int> g_term_in_fd{-1};
std::atomic<int> g_term_out_fd{-1};
struct termios g_saved_termios{};
std::atomic<bool> g_sigwinch_flag{false};
std::atomic<bool> g_sigcont_flag{false};
std::atomic<bool> g_sigtstp_flag{false};

/// @brief Async-signal-safe write loop for restoring terminal modes on crash or signal.
void write_all_safe(int fd, std::string_view data) noexcept {
  if (fd < 0)
    return;
  const char* ptr = data.data();
  std::size_t remaining = data.size();
  while (remaining > 0) {
    const ssize_t n = ::write(fd, ptr, remaining);
    if (n > 0) {
      ptr += n;
      remaining -= static_cast<std::size_t>(n);
    } else if (n < 0 && errno == EINTR) {
      continue;
    } else {
      break;
    }
  }
}

/// @brief Restores terminal modes and termios in an async-signal-safe context.
void restore_terminal_signal_safe() noexcept {
  if (!g_term_active.load(std::memory_order_acquire))
    return;
  const int out_fd = g_term_out_fd.load(std::memory_order_relaxed);
  const int in_fd = g_term_in_fd.load(std::memory_order_relaxed);
  write_all_safe(out_fd, kLeaveSeq);
  if (in_fd >= 0)
    (void)::tcsetattr(in_fd, TCSANOW, &g_saved_termios);
}

void handle_winch(int /*sig*/) noexcept {
  g_sigwinch_flag.store(true, std::memory_order_release);
}

void handle_cont(int /*sig*/) noexcept {
  g_sigcont_flag.store(true, std::memory_order_release);
}

void handle_tstp(int /*sig*/) noexcept {
  g_sigtstp_flag.store(true, std::memory_order_release);
}

void handle_fatal_signal(int sig) noexcept {
  restore_terminal_signal_safe();
  (void)::signal(sig, SIG_DFL);
  (void)::raise(sig);
}

/// @brief Returns `true` if @p c is a valid SGR parameter byte (`0-9`, `;`, `:`).
bool is_sgr_param_byte(char c) noexcept {
  return (c >= '0' && c <= '9') || c == ';' || c == ':';
}

/// @brief Returns `true` when @p buf represents a complete safe SGR sequence (`\x1b[...m`).
bool is_safe_sgr(std::string_view buf) noexcept {
  if (buf.empty() || buf.back() != 'm')
    return false;
  if (buf.size() - 1 > kMaxSgrLen)
    return false;
  for (std::size_t i = 0; i + 1 < buf.size(); ++i) {
    if (!is_sgr_param_byte(buf[i]))
      return false;
  }
  return true;
}

/// @brief Formats one raw control byte visibly (`^A`..`^_`, `^?`).
void append_visible_ctrl(std::string& out, unsigned char byte) {
  if (byte == 0x7FU) {
    out += "^?";
  } else if (byte < 0x20U) {
    out.push_back('^');
    out.push_back(static_cast<char>('@' + byte));
  } else {
    out.push_back(static_cast<char>(byte));
  }
}

/// @brief Parses an unsigned decimal integer from @p s.
std::optional<int> parse_small_int(std::string_view s) noexcept {
  if (s.empty())
    return std::nullopt;
  int val = 0;
  const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
  if (ec != std::errc{} || ptr != s.data() + s.size() || val < 0)
    return std::nullopt;
  return val;
}

/// @brief Splits @p s by @p delim without allocating.
std::vector<std::string_view> split_sv(std::string_view s, char delim) {
  std::vector<std::string_view> parts;
  std::size_t pos = 0;
  while (true) {
    const std::size_t next = s.find(delim, pos);
    if (next == std::string_view::npos) {
      parts.push_back(s.substr(pos));
      break;
    }
    parts.push_back(s.substr(pos, next - pos));
    pos = next + 1;
  }
  return parts;
}

/// @brief Returns the expected UTF-8 sequence length for lead byte @p lead (`0` if invalid).
constexpr std::size_t utf8_len(unsigned char lead) noexcept {
  if (lead < 0x80U)
    return 1;
  if (lead >= 0xC2U && lead <= 0xDFU)
    return 2;
  if (lead >= 0xE0U && lead <= 0xEFU)
    return 3;
  if (lead >= 0xF0U && lead <= 0xF4U)
    return 4;
  return 0;
}

/// @brief Returns `true` when code point @p cp is a zero-width combining or format character.
bool is_zero_width(char32_t cp) noexcept {
  if (cp == 0)
    return true;
  if (cp >= 0x0300 && cp <= 0x036F) // Combining Diacritical Marks
    return true;
  if (cp >= 0x1AB0 && cp <= 0x1AFF) // Combining Diacritical Marks Extended
    return true;
  if (cp >= 0x1DC0 && cp <= 0x1DFF) // Combining Diacritical Marks Supplement
    return true;
  if (cp >= 0x200B && cp <= 0x200F) // Zero-width space/joiners/marks
    return true;
  if (cp >= 0x202A && cp <= 0x202E) // Bidi embedding/override
    return true;
  if (cp >= 0x2060 && cp <= 0x206F) // Word joiner / invisibles
    return true;
  if (cp >= 0x20D0 && cp <= 0x20FF) // Combining Diacritical Marks for Symbols
    return true;
  if (cp >= 0xFE00 && cp <= 0xFE0F) // Variation Selectors
    return true;
  if (cp >= 0xFE20 && cp <= 0xFE2F) // Combining Half Marks
    return true;
  if (cp == 0xFEFF) // BOM / ZWNBSP
    return true;
  if (cp >= 0xE0100 && cp <= 0xE01EF) // Variation Selectors Supplement
    return true;
  return false;
}

/// @brief Returns `true` when code point @p cp occupies two terminal columns (East Asian Wide /
///        Fullwidth or common wide emoji).
bool is_wide_char(char32_t cp) noexcept {
  if (cp < 0x1100)
    return false;
  return (cp <= 0x115F) ||                   // Hangul Jamo init
         (cp >= 0x2329 && cp <= 0x232A) ||   // Angle brackets
         (cp >= 0x2614 && cp <= 0x2615) ||   // Umbrella/beverage emoji
         (cp >= 0x2648 && cp <= 0x2653) ||   // Zodiac emoji
         (cp >= 0x267F && cp <= 0x267F) ||   // Wheelchair
         (cp >= 0x2693 && cp <= 0x2693) ||   // Anchor
         (cp >= 0x26A1 && cp <= 0x26A1) ||   // High voltage
         (cp >= 0x26AA && cp <= 0x26AB) ||   // Circles
         (cp >= 0x26BD && cp <= 0x26BE) ||   // Balls
         (cp >= 0x26C4 && cp <= 0x26C5) ||   // Snowman/sun
         (cp >= 0x26CE && cp <= 0x26CE) ||   // Ophiuchus
         (cp >= 0x26D4 && cp <= 0x26D4) ||   // No entry
         (cp >= 0x26EA && cp <= 0x26EA) ||   // Church
         (cp >= 0x26F2 && cp <= 0x26F3) ||   // Fountain/golf
         (cp >= 0x26F5 && cp <= 0x26F5) ||   // Sailboat
         (cp >= 0x26FA && cp <= 0x26FA) ||   // Tent
         (cp >= 0x26FD && cp <= 0x26FD) ||   // Fuel pump
         (cp >= 0x2705 && cp <= 0x2705) ||   // Check mark
         (cp >= 0x270A && cp <= 0x270B) ||   // Hands
         (cp >= 0x2728 && cp <= 0x2728) ||   // Sparkles
         (cp >= 0x274C && cp <= 0x274C) ||   // Cross mark
         (cp >= 0x274E && cp <= 0x274E) ||   // Cross mark button
         (cp >= 0x2753 && cp <= 0x2755) ||   // Question/exclamation
         (cp >= 0x2757 && cp <= 0x2757) ||   // Exclamation
         (cp >= 0x2795 && cp <= 0x2797) ||   // Math emoji
         (cp >= 0x27B0 && cp <= 0x27B0) ||   // Curly loop
         (cp >= 0x27BF && cp <= 0x27BF) ||   // Double curly loop
         (cp >= 0x2E80 && cp <= 0xA4CF) ||   // CJK Radicals .. Yi
         (cp >= 0xAC00 && cp <= 0xD7A3) ||   // Hangul Syllables
         (cp >= 0xF900 && cp <= 0xFAFF) ||   // CJK Compatibility Ideographs
         (cp >= 0xFE10 && cp <= 0xFE19) ||   // Vertical Forms
         (cp >= 0xFE30 && cp <= 0xFE6F) ||   // CJK Compatibility Forms
         (cp >= 0xFF01 && cp <= 0xFF60) ||   // Fullwidth Forms
         (cp >= 0xFFE0 && cp <= 0xFFE6) ||   // Fullwidth Symbols
         (cp >= 0x1F000 && cp <= 0x1F02F) || // Mahjong
         (cp >= 0x1F0A0 && cp <= 0x1F0FF) || // Playing Cards
         (cp >= 0x1F100 && cp <= 0x1F64F) || // Enclosed / Emoticons / Pictographs
         (cp >= 0x1F680 && cp <= 0x1F6FF) || // Transport / Map
         (cp >= 0x1F900 && cp <= 0x1FAFF) || // Supplemental Symbols / Emoji
         (cp >= 0x20000 && cp <= 0x2FFFD) || // CJK Extension B-F
         (cp >= 0x30000 && cp <= 0x3FFFD);   // CJK Extension G+
}

/// @brief Normalizes pasted text line endings (`\r\n` and `\r` -> `\n`) and strips unsafe controls.
std::string normalize_paste_text(std::string_view raw) {
  std::string out;
  out.reserve(raw.size());
  for (std::size_t i = 0; i < raw.size(); ++i) {
    const auto c = static_cast<unsigned char>(raw[i]);
    if (raw[i] == '\r') {
      out.push_back('\n');
      if (i + 1 < raw.size() && raw[i + 1] == '\n')
        ++i;
    } else if (raw[i] == '\n' || raw[i] == '\t' || (c >= 0x20U && c != 0x7FU)) {
      out.push_back(raw[i]);
    }
  }
  return out;
}

} // namespace

DecodedUtf8 decode_utf8_one(std::string_view text) noexcept {
  if (text.empty())
    return {};
  const auto lead = static_cast<unsigned char>(text[0]);
  const std::size_t need = utf8_len(lead);
  if (need == 0 || need > text.size())
    return {.cp = 0xFFFD, .bytes = 1};
  if (need == 1)
    return {.cp = lead, .bytes = 1};
  char32_t cp = lead & ((1U << (7U - need)) - 1U);
  for (std::size_t i = 1; i < need; ++i) {
    const auto cont = static_cast<unsigned char>(text[i]);
    if ((cont & 0xC0U) != 0x80U)
      return {.cp = 0xFFFD, .bytes = 1};
    cp = (cp << 6U) | (cont & 0x3FU);
  }
  const char32_t min_cp = need == 2 ? 0x80U : (need == 3 ? 0x800U : 0x10000U);
  if (cp < min_cp || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU))
    return {.cp = 0xFFFD, .bytes = 1};
  return {.cp = cp, .bytes = need};
}

int char_display_width(char32_t cp) noexcept {
  if (cp < 0x20U || (cp >= 0x7FU && cp < 0xA0U))
    return 0;
  if (is_zero_width(cp))
    return 0;
  if (is_wide_char(cp))
    return 2;
  return 1;
}

std::size_t display_width(std::string_view text) noexcept {
  std::size_t width = 0;
  std::size_t i = 0;
  while (i < text.size()) {
    if (text[i] == '\x1b' && i + 1 < text.size() && text[i + 1] == '[') {
      const std::size_t end = text.find('m', i + 2);
      if (end != std::string_view::npos && end - (i + 2) <= kMaxSgrLen &&
          is_safe_sgr(text.substr(i + 2, end - (i + 1)))) {
        i = end + 1;
        continue;
      }
    }
    const DecodedUtf8 d = decode_utf8_one(text.substr(i));
    width += static_cast<std::size_t>(char_display_width(d.cp));
    i += d.bytes;
  }
  return width;
}

std::string strip_sgr(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  std::size_t i = 0;
  while (i < text.size()) {
    if (text[i] == '\x1b' && i + 1 < text.size() && text[i + 1] == '[') {
      const std::size_t end = text.find('m', i + 2);
      if (end != std::string_view::npos && end - (i + 2) <= kMaxSgrLen &&
          is_safe_sgr(text.substr(i + 2, end - (i + 1)))) {
        i = end + 1;
        continue;
      }
    }
    out.push_back(text[i]);
    ++i;
  }
  return out;
}

std::string encode_base64(std::string_view data) {
  static constexpr std::string_view kAlphabet =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((data.size() + 2) / 3) * 4);
  std::size_t i = 0;
  while (i + 2 < data.size()) {
    const std::uint32_t v =
        (static_cast<std::uint32_t>(static_cast<unsigned char>(data[i])) << 16U) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(data[i + 1])) << 8U) |
        static_cast<std::uint32_t>(static_cast<unsigned char>(data[i + 2]));
    out.push_back(kAlphabet[(v >> 18U) & 0x3FU]);
    out.push_back(kAlphabet[(v >> 12U) & 0x3FU]);
    out.push_back(kAlphabet[(v >> 6U) & 0x3FU]);
    out.push_back(kAlphabet[v & 0x3FU]);
    i += 3;
  }
  if (i < data.size()) {
    const std::uint32_t b0 = static_cast<unsigned char>(data[i]);
    const std::uint32_t b1 = (i + 1 < data.size()) ? static_cast<unsigned char>(data[i + 1]) : 0U;
    const std::uint32_t v = (b0 << 16U) | (b1 << 8U);
    out.push_back(kAlphabet[(v >> 18U) & 0x3FU]);
    out.push_back(kAlphabet[(v >> 12U) & 0x3FU]);
    out.push_back((i + 1 < data.size()) ? kAlphabet[(v >> 6U) & 0x3FU] : '=');
    out.push_back('=');
  }
  return out;
}

std::string format_osc52_copy(std::string_view text) {
  return "\x1b]52;c;" + encode_base64(text) + "\x07";
}

void OutputSanitizer::emit_visible_seq(std::string& out, std::string_view prefix,
                                       std::string_view body) {
  out.append(prefix);
  for (const char c : body) {
    const auto b = static_cast<unsigned char>(c);
    if (b < 0x20U || b == 0x7FU)
      append_visible_ctrl(out, b);
    else
      out.push_back(c);
  }
}

std::string OutputSanitizer::sanitize(std::string_view chunk, bool allow_color) {
  std::string out;
  out.reserve(chunk.size());
  for (const char c : chunk) {
    const auto b = static_cast<unsigned char>(c);
    switch (state_) {
    case State::PendingCr:
      state_ = State::Normal;
      if (c == '\n') {
        out.push_back('\n');
        break;
      }
      out += "^M";
      // Fall through to process current byte in Normal state.
      [[fallthrough]];
    case State::Normal:
      if (c == '\x1b') {
        state_ = State::Esc;
        seq_buf_.clear();
      } else if (c == '\r') {
        state_ = State::PendingCr;
      } else if (c == '\n' || c == '\t') {
        out.push_back(c);
      } else if (b < 0x20U || b == 0x7FU) {
        append_visible_ctrl(out, b);
      } else {
        out.push_back(c);
      }
      break;
    case State::Esc:
      if (c == '[') {
        state_ = State::Csi;
        seq_buf_.clear();
      } else if (c == ']') {
        state_ = State::Osc;
        seq_buf_.clear();
      } else if (c == 'P' || c == 'X' || c == '^' || c == '_') {
        state_ = State::StringSeq;
        string_kind_ = c;
        seq_buf_.clear();
      } else {
        // Two-byte escape sequence rendered visibly.
        out += "^[";
        if (b < 0x20U || b == 0x7FU)
          append_visible_ctrl(out, b);
        else
          out.push_back(c);
        state_ = State::Normal;
      }
      break;
    case State::Csi:
      seq_buf_.push_back(c);
      if ((b >= 0x40U && b <= 0x7EU) || seq_buf_.size() >= kMaxCsiLen) {
        if (is_safe_sgr(seq_buf_)) {
          if (allow_color) {
            out += "\x1b[";
            out.append(seq_buf_);
          }
        } else {
          emit_visible_seq(out, "^[[", seq_buf_);
        }
        seq_buf_.clear();
        state_ = State::Normal;
      }
      break;
    case State::Osc:
      if (c == '\x07') {
        emit_visible_seq(out, "^[]", seq_buf_);
        seq_buf_.clear();
        state_ = State::Normal;
      } else if (c == '\x1b') {
        state_ = State::OscEsc;
      } else if (seq_buf_.size() >= kMaxStringSeqLen) {
        emit_visible_seq(out, "^[]", seq_buf_);
        seq_buf_.clear();
        state_ = State::Normal;
      } else {
        seq_buf_.push_back(c);
      }
      break;
    case State::OscEsc:
      if (c == '\\') {
        emit_visible_seq(out, "^[]", seq_buf_);
        seq_buf_.clear();
        state_ = State::Normal;
      } else {
        seq_buf_.push_back('\x1b');
        seq_buf_.push_back(c);
        state_ = State::Osc;
      }
      break;
    case State::StringSeq:
      if (c == '\x1b') {
        state_ = State::StringEsc;
      } else if (seq_buf_.size() >= kMaxStringSeqLen) {
        std::string prefix = "^[";
        prefix.push_back(string_kind_);
        emit_visible_seq(out, prefix, seq_buf_);
        seq_buf_.clear();
        state_ = State::Normal;
      } else {
        seq_buf_.push_back(c);
      }
      break;
    case State::StringEsc:
      if (c == '\\') {
        std::string prefix = "^[";
        prefix.push_back(string_kind_);
        emit_visible_seq(out, prefix, seq_buf_);
        seq_buf_.clear();
        state_ = State::Normal;
      } else {
        seq_buf_.push_back('\x1b');
        seq_buf_.push_back(c);
        state_ = State::StringSeq;
      }
      break;
    }
  }
  return out;
}

std::string OutputSanitizer::flush() {
  std::string out;
  switch (state_) {
  case State::Normal:
    break;
  case State::PendingCr:
    out += "^M";
    break;
  case State::Esc:
    out += "^[";
    break;
  case State::Csi:
    emit_visible_seq(out, "^[[", seq_buf_);
    break;
  case State::Osc:
  case State::OscEsc:
    emit_visible_seq(out, "^[]", seq_buf_);
    break;
  case State::StringSeq:
  case State::StringEsc: {
    std::string prefix = "^[";
    prefix.push_back(string_kind_);
    emit_visible_seq(out, prefix, seq_buf_);
    break;
  }
  }
  state_ = State::Normal;
  seq_buf_.clear();
  return out;
}

std::vector<TermEvent> InputDecoder::feed(std::string_view bytes) {
  std::vector<TermEvent> out;
  buf_.append(bytes);

  while (!buf_.empty()) {
    if (in_paste_) {
      constexpr std::string_view kPasteEnd = "\x1b[201~";
      const std::size_t end_pos = buf_.find(kPasteEnd);
      if (end_pos != std::string::npos) {
        paste_buf_.append(buf_.data(), end_pos);
        buf_.erase(0, end_pos + kPasteEnd.size());
        in_paste_ = false;
        out.emplace_back(PasteEvent{.text = normalize_paste_text(paste_buf_)});
        paste_buf_.clear();
        continue;
      }
      // Keep up to kPasteEnd.size()-1 trailing bytes in case the end marker splits across reads.
      if (buf_.size() > kPasteEnd.size() - 1) {
        const std::size_t safe = buf_.size() - (kPasteEnd.size() - 1);
        paste_buf_.append(buf_.data(), safe);
        buf_.erase(0, safe);
      }
      break;
    }

    const auto consumed = try_decode_one(out);
    if (!consumed)
      break;
    buf_.erase(0, *consumed);
  }
  return out;
}

bool InputDecoder::has_pending_escape() const noexcept {
  return !in_paste_ && buf_ == "\x1b";
}

std::optional<TermEvent> InputDecoder::flush_pending_escape() {
  if (!has_pending_escape())
    return std::nullopt;
  buf_.clear();
  return KeyEvent{.key = TermKey::Escape};
}

std::optional<std::size_t> InputDecoder::try_decode_one(std::vector<TermEvent>& out) {
  const auto b0 = static_cast<unsigned char>(buf_[0]);

  if (b0 == 0x1BU) {
    if (buf_.size() < 2)
      return std::nullopt;
    const char b1 = buf_[1];
    if (b1 == '\r' || b1 == '\n') {
      out.emplace_back(KeyEvent{.key = TermKey::Enter, .alt = true});
      return 2;
    }
    if (b1 == 0x7F || b1 == '\b') {
      out.emplace_back(KeyEvent{.key = TermKey::DeleteWordLeft, .alt = true});
      return 2;
    }
    if (b1 == 'b' || b1 == 'B') {
      out.emplace_back(KeyEvent{.key = TermKey::WordLeft, .alt = true});
      return 2;
    }
    if (b1 == 'f' || b1 == 'F') {
      out.emplace_back(KeyEvent{.key = TermKey::WordRight, .alt = true});
      return 2;
    }
    if (b1 == 'd' || b1 == 'D') {
      out.emplace_back(KeyEvent{.key = TermKey::DeleteWordRight, .alt = true});
      return 2;
    }
    if (b1 == 'z' || b1 == 'Z') {
      out.emplace_back(KeyEvent{.key = TermKey::Redo, .alt = true});
      return 2;
    }
    if (b1 == '[') {
      // CSI sequence: find final byte in 0x40..0x7E.
      std::size_t i = 2;
      while (i < buf_.size()) {
        const auto ch = static_cast<unsigned char>(buf_[i]);
        if (ch >= 0x40U && ch <= 0x7EU) {
          const std::string_view params(buf_.data() + 2, i - 2);
          const char final_byte = buf_[i];
          if (params == "200" && final_byte == '~') {
            in_paste_ = true;
            paste_buf_.clear();
          } else if (params.starts_with('<') && (final_byte == 'M' || final_byte == 'm')) {
            decode_sgr_mouse(params.substr(1), final_byte, out);
          } else {
            decode_csi(params, final_byte, out);
          }
          return i + 1;
        }
        if (i - 2 >= kMaxCsiLen)
          return i + 1;
        ++i;
      }
      return std::nullopt;
    }
    if (b1 == 'O') {
      if (buf_.size() < 3)
        return std::nullopt;
      switch (buf_[2]) {
      case 'H':
        out.emplace_back(KeyEvent{.key = TermKey::Home});
        break;
      case 'F':
        out.emplace_back(KeyEvent{.key = TermKey::End});
        break;
      case 'A':
        out.emplace_back(KeyEvent{.key = TermKey::Up});
        break;
      case 'B':
        out.emplace_back(KeyEvent{.key = TermKey::Down});
        break;
      case 'C':
        out.emplace_back(KeyEvent{.key = TermKey::Right});
        break;
      case 'D':
        out.emplace_back(KeyEvent{.key = TermKey::Left});
        break;
      default:
        break;
      }
      return 3;
    }
    // Unrecognized Alt+<char>: ignore cleanly.
    return 2;
  }

  switch (b0) {
  case '\r':
    // Swallow '\n' in CRLF pair when already buffered.
    out.emplace_back(KeyEvent{.key = TermKey::Enter});
    return (buf_.size() > 1 && buf_[1] == '\n') ? 2 : 1;
  case '\n':
    out.emplace_back(KeyEvent{.key = TermKey::Enter});
    return 1;
  case 0x7F:
  case '\b':
    out.emplace_back(KeyEvent{.key = TermKey::Backspace});
    return 1;
  case '\t':
    out.emplace_back(KeyEvent{.key = TermKey::Tab});
    return 1;
  case 0x01: // Ctrl-A
    out.emplace_back(KeyEvent{.key = TermKey::Home, .ctrl = true});
    return 1;
  case 0x03: // Ctrl-C
    out.emplace_back(KeyEvent{.key = TermKey::CtrlC, .ctrl = true});
    return 1;
  case 0x04: // Ctrl-D
    out.emplace_back(KeyEvent{.key = TermKey::CtrlD, .ctrl = true});
    return 1;
  case 0x05: // Ctrl-E
    out.emplace_back(KeyEvent{.key = TermKey::End, .ctrl = true});
    return 1;
  case 0x0B: // Ctrl-K
    out.emplace_back(KeyEvent{.key = TermKey::CtrlK, .ctrl = true});
    return 1;
  case 0x0C: // Ctrl-L
    out.emplace_back(KeyEvent{.key = TermKey::CtrlL, .ctrl = true});
    return 1;
  case 0x12: // Ctrl-R
    out.emplace_back(KeyEvent{.key = TermKey::CtrlR, .ctrl = true});
    return 1;
  case 0x15: // Ctrl-U
    out.emplace_back(KeyEvent{.key = TermKey::CtrlU, .ctrl = true});
    return 1;
  case 0x17: // Ctrl-W
    out.emplace_back(KeyEvent{.key = TermKey::CtrlW, .ctrl = true});
    return 1;
  case 0x19: // Ctrl-Y
    out.emplace_back(KeyEvent{.key = TermKey::CtrlY, .ctrl = true});
    return 1;
  case 0x1A: // Ctrl-Z
    out.emplace_back(KeyEvent{.key = TermKey::CtrlZ, .ctrl = true});
    return 1;
  case 0x1F: // Ctrl-_
    out.emplace_back(KeyEvent{.key = TermKey::Undo, .ctrl = true});
    return 1;
  default:
    break;
  }

  if (b0 < 0x20U)
    return 1;

  const std::size_t need = utf8_len(b0);
  if (need == 0)
    return 1;
  if (buf_.size() < need)
    return std::nullopt;
  out.emplace_back(CharEvent{.text = buf_.substr(0, need)});
  return need;
}

void InputDecoder::decode_csi(std::string_view params, char final_byte,
                              std::vector<TermEvent>& out) {
  const auto parts = split_sv(params, ';');
  const int p0 = parts.empty() ? 0 : parse_small_int(parts[0]).value_or(0);
  const int mod = parts.size() >= 2 ? parse_small_int(parts[1]).value_or(1) : 1;
  const bool shift = ((mod - 1) & 1) != 0;
  const bool alt = ((mod - 1) & 2) != 0;
  const bool ctrl = ((mod - 1) & 4) != 0;

  // CSI u (Kitty keyboard protocol): `\x1b[13;2u` for Shift+Enter.
  if (final_byte == 'u') {
    if (p0 == 13 && (shift || alt))
      out.emplace_back(KeyEvent{.key = TermKey::Enter, .alt = alt, .ctrl = ctrl, .shift = shift});
    else if (p0 == 13)
      out.emplace_back(KeyEvent{.key = TermKey::Enter});
    else if (p0 == 127 && alt)
      out.emplace_back(KeyEvent{.key = TermKey::DeleteWordLeft, .alt = true});
    else if (p0 == 'z' && ctrl && shift)
      out.emplace_back(KeyEvent{.key = TermKey::Redo, .ctrl = true, .shift = true});
    else if (p0 == 'z' && ctrl)
      out.emplace_back(KeyEvent{.key = TermKey::CtrlZ, .ctrl = true});
    return;
  }

  // xterm modifyOtherKeys: `\x1b[27;2;13~` for Shift+Enter.
  if (final_byte == '~' && p0 == 27 && parts.size() >= 3) {
    const int key_code = parse_small_int(parts[2]).value_or(0);
    if (key_code == 13)
      out.emplace_back(KeyEvent{.key = TermKey::Enter, .alt = alt, .ctrl = ctrl, .shift = shift});
    return;
  }

  switch (final_byte) {
  case 'A':
    out.emplace_back(KeyEvent{.key = TermKey::Up, .alt = alt, .ctrl = ctrl, .shift = shift});
    break;
  case 'B':
    out.emplace_back(KeyEvent{.key = TermKey::Down, .alt = alt, .ctrl = ctrl, .shift = shift});
    break;
  case 'C':
    if (ctrl || alt)
      out.emplace_back(KeyEvent{.key = TermKey::WordRight, .alt = alt, .ctrl = ctrl});
    else
      out.emplace_back(KeyEvent{.key = TermKey::Right, .shift = shift});
    break;
  case 'D':
    if (ctrl || alt)
      out.emplace_back(KeyEvent{.key = TermKey::WordLeft, .alt = alt, .ctrl = ctrl});
    else
      out.emplace_back(KeyEvent{.key = TermKey::Left, .shift = shift});
    break;
  case 'H':
    out.emplace_back(KeyEvent{.key = TermKey::Home, .alt = alt, .ctrl = ctrl, .shift = shift});
    break;
  case 'F':
    out.emplace_back(KeyEvent{.key = TermKey::End, .alt = alt, .ctrl = ctrl, .shift = shift});
    break;
  case '~':
    switch (p0) {
    case 1:
    case 7:
      out.emplace_back(KeyEvent{.key = TermKey::Home});
      break;
    case 3:
      out.emplace_back(KeyEvent{.key = (ctrl || alt) ? TermKey::DeleteWordRight : TermKey::Delete,
                                .alt = alt,
                                .ctrl = ctrl});
      break;
    case 4:
    case 8:
      out.emplace_back(KeyEvent{.key = TermKey::End});
      break;
    case 5:
      out.emplace_back(KeyEvent{.key = TermKey::PageUp});
      break;
    case 6:
      out.emplace_back(KeyEvent{.key = TermKey::PageDown});
      break;
    default:
      break;
    }
    break;
  default:
    break;
  }
}

void InputDecoder::decode_sgr_mouse(std::string_view params, char final_byte,
                                    std::vector<TermEvent>& out) {
  const auto parts = split_sv(params, ';');
  if (parts.size() != 3)
    return;
  const auto raw_btn = parse_small_int(parts[0]);
  const auto x = parse_small_int(parts[1]);
  const auto y = parse_small_int(parts[2]);
  if (!raw_btn || !x || !y)
    return;

  const int btn = *raw_btn;
  const bool shift = (btn & 4) != 0;
  const int col = std::max(0, *x - 1);
  const int row = std::max(0, *y - 1);

  if ((btn & 64) != 0) {
    out.emplace_back(MouseEvent{
        .kind = (btn & 1) == 0 ? MouseKind::WheelUp : MouseKind::WheelDown,
        .col = col,
        .row = row,
        .button = btn & 3,
        .shift = shift,
    });
    return;
  }

  MouseKind kind = MouseKind::Press;
  if (final_byte == 'm')
    kind = MouseKind::Release;
  else if ((btn & 32) != 0)
    kind = MouseKind::Drag;
  out.emplace_back(MouseEvent{
      .kind = kind,
      .col = col,
      .row = row,
      .button = btn & 3,
      .shift = shift,
  });
}

TermSize query_terminal_size(int fd) noexcept {
  struct winsize ws{};
  if (fd >= 0 && ::ioctl(fd, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0)
    return TermSize{.cols = ws.ws_col, .rows = ws.ws_row};
  return TermSize{.cols = 80, .rows = 24};
}

bool consume_sigwinch() noexcept {
  return g_sigwinch_flag.exchange(false, std::memory_order_acq_rel);
}

bool consume_sigcont() noexcept {
  return g_sigcont_flag.exchange(false, std::memory_order_acq_rel);
}

bool consume_sigtstp() noexcept {
  return g_sigtstp_flag.exchange(false, std::memory_order_acq_rel);
}

RawTerminalGuard::RawTerminalGuard(int in_fd, int out_fd) : in_fd_(in_fd), out_fd_(out_fd) {
  if (in_fd_ < 0 || out_fd_ < 0 || ::isatty(in_fd_) == 0 || ::isatty(out_fd_) == 0)
    return;
  if (::tcgetattr(in_fd_, &g_saved_termios) != 0)
    return;

  struct termios raw = g_saved_termios;
  raw.c_iflag &= ~static_cast<tcflag_t>(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
  raw.c_oflag &= ~static_cast<tcflag_t>(OPOST);
  raw.c_cflag |= static_cast<tcflag_t>(CS8);
  raw.c_lflag &= ~static_cast<tcflag_t>(ECHO | ICANON | IEXTEN | ISIG);
  raw.c_cc[VMIN] = 0;
  raw.c_cc[VTIME] = 0;
  if (::tcsetattr(in_fd_, TCSAFLUSH, &raw) != 0)
    return;

  active_ = true;
  g_term_in_fd.store(in_fd_, std::memory_order_relaxed);
  g_term_out_fd.store(out_fd_, std::memory_order_relaxed);
  g_term_active.store(true, std::memory_order_release);

  struct sigaction sa_winch{};
  sa_winch.sa_handler = &handle_winch;
  sigemptyset(&sa_winch.sa_mask);
  (void)::sigaction(SIGWINCH, &sa_winch, nullptr);

  struct sigaction sa_cont{};
  sa_cont.sa_handler = &handle_cont;
  sigemptyset(&sa_cont.sa_mask);
  (void)::sigaction(SIGCONT, &sa_cont, nullptr);

  struct sigaction sa_tstp{};
  sa_tstp.sa_handler = &handle_tstp;
  sigemptyset(&sa_tstp.sa_mask);
  (void)::sigaction(SIGTSTP, &sa_tstp, nullptr);

  struct sigaction sa_fatal{};
  sa_fatal.sa_handler = &handle_fatal_signal;
  sigemptyset(&sa_fatal.sa_mask);
  for (int sig : {SIGTERM, SIGHUP, SIGQUIT, SIGABRT, SIGSEGV, SIGBUS, SIGFPE, SIGILL})
    (void)::sigaction(sig, &sa_fatal, nullptr);

  enter_modes();
}

RawTerminalGuard::~RawTerminalGuard() {
  if (!active_)
    return;
  if (!suspended_)
    leave_modes();
  (void)::tcsetattr(in_fd_, TCSAFLUSH, &g_saved_termios);
  g_term_active.store(false, std::memory_order_release);
  g_term_in_fd.store(-1, std::memory_order_relaxed);
  g_term_out_fd.store(-1, std::memory_order_relaxed);
  for (int sig : {SIGWINCH, SIGCONT, SIGTSTP, SIGTERM, SIGHUP, SIGQUIT, SIGABRT, SIGSEGV, SIGBUS,
                  SIGFPE, SIGILL}) {
    (void)::signal(sig, SIG_DFL);
  }
}

void RawTerminalGuard::suspend_for_sigtstp() {
  if (!active_ || suspended_)
    return;
  leave_modes();
  (void)::tcsetattr(in_fd_, TCSAFLUSH, &g_saved_termios);
  suspended_ = true;
  (void)::signal(SIGTSTP, SIG_DFL);
  (void)::raise(SIGTSTP);
}

void RawTerminalGuard::resume_after_sigcont() {
  if (!active_ || !suspended_)
    return;
  struct sigaction sa_tstp{};
  sa_tstp.sa_handler = &handle_tstp;
  sigemptyset(&sa_tstp.sa_mask);
  (void)::sigaction(SIGTSTP, &sa_tstp, nullptr);

  struct termios raw = g_saved_termios;
  raw.c_iflag &= ~static_cast<tcflag_t>(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
  raw.c_oflag &= ~static_cast<tcflag_t>(OPOST);
  raw.c_cflag |= static_cast<tcflag_t>(CS8);
  raw.c_lflag &= ~static_cast<tcflag_t>(ECHO | ICANON | IEXTEN | ISIG);
  raw.c_cc[VMIN] = 0;
  raw.c_cc[VTIME] = 0;
  (void)::tcsetattr(in_fd_, TCSAFLUSH, &raw);
  enter_modes();
  suspended_ = false;
}

void RawTerminalGuard::write_all(std::string_view bytes) const noexcept {
  write_all_safe(out_fd_, bytes);
}

void RawTerminalGuard::enter_modes() const noexcept {
  write_all_safe(out_fd_, kEnterSeq);
}

void RawTerminalGuard::leave_modes() const noexcept {
  write_all_safe(out_fd_, kLeaveSeq);
}

} // namespace tulia::driver::repl
