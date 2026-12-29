/// @file
/// @brief Implementation of tulia::diag::DiagnosticEngine and caret snippet renderer.

#include "tulia/diag/diagnostic.hpp"

#include "tulia/diag/codes.hpp"

#include <algorithm>
#include <iomanip>
#include <iterator>
#include <utility>

namespace tulia::diag {

namespace {

/// Maximum Unicode code points shown before or after the highlighted span on a diagnostic line.
constexpr std::size_t kMaxSideChars = 80;
/// Maximum Unicode code points shown inside a single highlighted span before middle-shortening.
constexpr std::size_t kMaxSpanChars = 80;
/// Maximum Unicode code points shown on a surrounding context line.
constexpr std::size_t kMaxContextChars = 160;

/// @brief Counts the base-10 digits needed to display line number @p n.
/// @param n Non-negative line number.
/// @return Minimum gutter width in characters (at least 1).
std::size_t digit_count(std::size_t n) noexcept {
  std::size_t width = 1;
  while (n >= 10) {
    n /= 10;
    ++width;
  }
  return width;
}

/// @brief Reports whether @p byte is a UTF-8 continuation byte (`10xxxxxx`).
/// @param byte Byte to test.
/// @return True for continuation bytes.
bool is_utf8_cont(char byte) noexcept {
  return (static_cast<unsigned char>(byte) & 0xC0U) == 0x80U;
}

/// @brief Counts Unicode code points in UTF-8 @p text.
/// @param text UTF-8 string view.
/// @return Number of leading bytes.
std::size_t count_codepoints(std::string_view text) noexcept {
  std::size_t count = 0;
  for (const char ch : text)
    if (!is_utf8_cont(ch))
      ++count;
  return count;
}

/// @brief Moves @p pos forward by up to @p count UTF-8 code points without splitting any character.
/// @param text UTF-8 string view.
/// @param pos Starting byte offset (clamped to `text.size()`).
/// @param count Maximum code points to advance.
/// @return Resulting byte offset on a code-point boundary.
std::size_t advance_codepoints(std::string_view text, std::size_t pos, std::size_t count) noexcept {
  pos = std::min(pos, text.size());
  while (pos < text.size() && is_utf8_cont(text[pos]))
    ++pos;
  std::size_t seen = 0;
  while (pos < text.size() && seen < count) {
    ++pos;
    while (pos < text.size() && is_utf8_cont(text[pos]))
      ++pos;
    ++seen;
  }
  return pos;
}

/// @brief Moves @p pos backward by up to @p count UTF-8 code points without splitting any
/// character.
/// @param text UTF-8 string view.
/// @param pos Starting byte offset (clamped to `text.size()`).
/// @param count Maximum code points to move left.
/// @return Resulting byte offset on a code-point boundary.
std::size_t retreat_codepoints(std::string_view text, std::size_t pos, std::size_t count) noexcept {
  pos = std::min(pos, text.size());
  while (pos > 0 && pos < text.size() && is_utf8_cont(text[pos]))
    --pos;
  std::size_t seen = 0;
  while (pos > 0 && seen < count) {
    --pos;
    while (pos > 0 && is_utf8_cont(text[pos]))
      --pos;
    ++seen;
  }
  return pos;
}

/// @brief Resolves the SourceBuffer for a secondary span.
/// @param span Secondary span whose file id to look up.
/// @param primary Primary diagnostic buffer.
/// @param lookup_source Optional cross-file buffer resolver.
/// @return Pointer to the matching buffer, or `nullptr` if unavailable.
const source::SourceBuffer* resolve_related_source(const source::SourceSpan& span,
                                                   const source::SourceBuffer& primary,
                                                   const SourceLookup& lookup_source) {
  if (span.start.file == primary.file_id())
    return &primary;
  return lookup_source ? lookup_source(span.start.file) : nullptr;
}

/// @brief Writes @p text on a single line, replacing embedded newlines with spaces.
/// @param text Message text to write.
/// @param out Destination output stream.
void write_single_line(std::string_view text, std::ostream& out) {
  std::ranges::replace_copy(text, std::ostreambuf_iterator<char>(out), '\n', ' ');
}

/// @brief Renders a source-location header and context snippet with an underline.
/// @param span Highlighted source span.
/// @param source Buffer containing the span.
/// @param out Destination output stream.
/// @param context_lines Surrounding context lines to show before and after the target line.
/// @param gutter_width Width of the line-number gutter.
/// @param head_char First underline character (`^` for primary, `-` for secondary).
/// @param tail_char Continuation underline character (`~` for primary, `-` for secondary).
void render_snippet(const source::SourceSpan& span, const source::SourceBuffer& source,
                    std::ostream& out, std::size_t context_lines, std::size_t gutter_width,
                    char head_char, char tail_char) {
  const std::size_t target_line =
      std::clamp<std::size_t>(span.start.line, 1, std::max<std::size_t>(source.line_count(), 1));
  const std::size_t target_col = std::max<std::size_t>(span.start.column, 1);

  const std::size_t first_line = target_line > context_lines ? target_line - context_lines : 1;
  const std::size_t last_line = std::min(source.line_count(), target_line + context_lines);
  const std::string blank_gutter(gutter_width, ' ');

  out << ' ' << blank_gutter << "--> " << source.name() << ':' << target_line << ':' << target_col
      << '\n';
  out << ' ' << blank_gutter << " |\n";

  for (std::size_t line = first_line; line <= last_line; ++line) {
    const std::string_view text = source.line_text(line);
    if (line != target_line) {
      out << ' ' << std::setw(static_cast<int>(gutter_width)) << line << " | ";
      if (count_codepoints(text) > kMaxContextChars) {
        const std::size_t cut = advance_codepoints(text, 0, kMaxContextChars);
        out << text.substr(0, cut) << "...\n";
      } else {
        out << text << '\n';
      }
      continue;
    }

    const std::size_t prefix_len = target_col - 1;
    std::size_t span_start = std::min(prefix_len, text.size());
    while (span_start > 0 && span_start < text.size() && is_utf8_cont(text[span_start]))
      --span_start;
    const std::size_t avail = span_start < text.size() ? (text.size() - span_start) : 0;
    const std::size_t raw_span_bytes =
        avail > 0 ? std::clamp<std::size_t>(span.length, 1, avail) : 0;
    std::size_t span_end = std::min(span_start + raw_span_bytes, text.size());
    while (span_end < text.size() && is_utf8_cont(text[span_end]))
      ++span_end;

    const std::size_t left_start = retreat_codepoints(text, span_start, kMaxSideChars);
    const std::size_t right_end = advance_codepoints(text, span_end, kMaxSideChars);
    const bool trim_left = left_start > 0;
    const bool trim_right = right_end < text.size();

    const std::string_view left_slice = text.substr(left_start, span_start - left_start);
    const std::string_view span_slice = text.substr(span_start, span_end - span_start);
    const std::string_view right_slice = text.substr(span_end, right_end - span_end);
    const std::string shown_span = shorten_middle(span_slice, kMaxSpanChars);

    out << ' ' << std::setw(static_cast<int>(gutter_width)) << line << " | ";
    if (trim_left)
      out << "...";
    out << left_slice << shown_span << right_slice;
    if (trim_right)
      out << "...";
    out << '\n';

    out << ' ' << blank_gutter << " | ";
    if (trim_left)
      out << "   ";
    // Preserve literal tabs before the caret so alignment matches the terminal's tab stops.
    for (const char ch : left_slice) {
      if (is_utf8_cont(ch))
        continue;
      out << (ch == '\t' ? '\t' : ' ');
    }
    if (prefix_len > text.size()) {
      const std::size_t extra = std::min<std::size_t>(prefix_len - text.size(), kMaxSideChars);
      for (std::size_t i = 0; i < extra; ++i)
        out << ' ';
    }

    const std::size_t caret_cols = std::max<std::size_t>(count_codepoints(shown_span), 1);
    out << head_char;
    for (std::size_t i = 1; i < caret_cols; ++i)
      out << tail_char;
    out << '\n';
  }
}

} // namespace

std::string shorten_middle(std::string_view text, std::size_t max_chars) {
  const std::size_t limit = std::max<std::size_t>(max_chars, 7);
  const std::size_t total = count_codepoints(text);
  if (total <= limit)
    return std::string(text);
  const std::size_t head_chars = (limit - 3U) / 2U;
  const std::size_t tail_chars = limit - 3U - head_chars;
  const std::size_t head_end = advance_codepoints(text, 0, head_chars);
  const std::size_t tail_start = retreat_codepoints(text, text.size(), tail_chars);
  std::string out;
  out.reserve(head_end + 3U + (text.size() - tail_start));
  out.append(text.substr(0, head_end));
  out.append("...");
  out.append(text.substr(tail_start));
  return out;
}

DiagnosticEngine::DiagnosticEngine(std::size_t max_errors) noexcept : max_errors_(max_errors) {}

void DiagnosticEngine::report(Diagnostic diag) {
  if (diag.severity == DiagnosticSeverity::Error) {
    if (max_errors_ > 0 && error_count_ >= max_errors_)
      return;
    ++error_count_;
  } else if (diag.severity == DiagnosticSeverity::Warning) {
    ++warning_count_;
  }
  diagnostics_.push_back(std::move(diag));
}

void DiagnosticEngine::report(Code code, std::string message, source::SourceSpan span,
                              std::string hint) {
  report(Diagnostic{
      .severity = info(code).kind == CodeKind::Warning ? DiagnosticSeverity::Warning
                                                       : DiagnosticSeverity::Error,
      .code = code,
      .message = std::move(message),
      .span = span,
      .hint = std::move(hint),
      .related = {},
  });
}

void DiagnosticEngine::clear() noexcept {
  diagnostics_.clear();
  error_count_ = 0;
  warning_count_ = 0;
}

std::string_view to_string(DiagnosticSeverity severity) noexcept {
  switch (severity) {
  case DiagnosticSeverity::Note:
    return "note";
  case DiagnosticSeverity::Warning:
    return "warning";
  case DiagnosticSeverity::Error:
    return "error";
  }
  return "error";
}

void render_diagnostic(const Diagnostic& diag, const source::SourceBuffer& source,
                       std::ostream& out, std::size_t context_lines,
                       const SourceLookup& lookup_source) {
  out << to_string(diag.severity) << '[' << to_string(diag.code) << "]: " << diag.message << '\n';

  const std::size_t target_line = std::clamp<std::size_t>(
      diag.span.start.line, 1, std::max<std::size_t>(source.line_count(), 1));
  const std::size_t last_line = std::min(source.line_count(), target_line + context_lines);
  const std::size_t gutter_width = digit_count(last_line);
  const std::string blank_gutter(gutter_width, ' ');

  render_snippet(diag.span, source, out, context_lines, gutter_width, '^', '~');

  for (const RelatedSpan& rel : diag.related) {
    if (rel.span) {
      if (const source::SourceBuffer* rel_buf =
              resolve_related_source(*rel.span, source, lookup_source);
          rel_buf != nullptr) {
        out << "note: " << rel.message << '\n';
        const std::size_t rel_line = std::clamp<std::size_t>(
            rel.span->start.line, 1, std::max<std::size_t>(rel_buf->line_count(), 1));
        const std::size_t rel_gutter = std::max(gutter_width, digit_count(rel_line));
        render_snippet(*rel.span, *rel_buf, out, 0, rel_gutter, '-', '-');
        continue;
      }
    }
    out << ' ' << blank_gutter << " = note: " << rel.message << '\n';
  }

  if (!diag.hint.empty()) {
    out << ' ' << blank_gutter << " |\n";
    out << ' ' << blank_gutter << " = hint: " << diag.hint << '\n';
  }
}

void render_short(const Diagnostic& diag, const source::SourceBuffer& source, std::ostream& out,
                  const SourceLookup& lookup_source) {
  const std::size_t primary_line = std::max<std::size_t>(diag.span.start.line, 1);
  const std::size_t primary_col = std::max<std::size_t>(diag.span.start.column, 1);
  out << source.name() << ':' << primary_line << ':' << primary_col << ": "
      << to_string(diag.severity) << '[' << to_string(diag.code) << "]: ";
  // A message of several lines would look like several diagnostics.
  write_single_line(diag.message, out);
  out << '\n';

  for (const RelatedSpan& rel : diag.related) {
    if (rel.span) {
      if (const source::SourceBuffer* rel_buf =
              resolve_related_source(*rel.span, source, lookup_source);
          rel_buf != nullptr) {
        out << rel_buf->name() << ':' << std::max<std::size_t>(rel.span->start.line, 1) << ':'
            << std::max<std::size_t>(rel.span->start.column, 1) << ": note: ";
        write_single_line(rel.message, out);
        out << '\n';
        continue;
      }
    }
    out << source.name() << ':' << primary_line << ':' << primary_col << ": note: ";
    write_single_line(rel.message, out);
    out << '\n';
  }
}

} // namespace tulia::diag
