/// @file
/// @brief Structured compiler diagnostics and source-context caret renderer.

#ifndef TULIA_DIAG_DIAGNOSTIC_HPP
#define TULIA_DIAG_DIAGNOSTIC_HPP

#include "tulia/source/source_buffer.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

/// @brief Diagnostic collection and human-readable source-snippet rendering.
namespace tulia::diag {

enum class Code : std::uint8_t;

/// @brief Diagnostic severity level.
enum class DiagnosticSeverity : std::uint8_t {
  Note,    ///< Informational note attached to another diagnostic.
  Warning, ///< Non-fatal warning that does not abort compilation.
  Error,   ///< Compilation-halting error.
};

/// @brief Secondary source location or informational note attached to a Diagnostic.
struct RelatedSpan {
  std::optional<source::SourceSpan> span; ///< Optional source span; omit for spanless notes.
  std::string message;                    ///< Concise lowercase label or explanation.
};

/// @brief Resolves a `SourceLocation::file` id to its SourceBuffer, or returns `nullptr`.
using SourceLookup = std::function<const source::SourceBuffer*(std::uint32_t)>;

/// @brief Structured compiler diagnostic anchored to a source span.
struct Diagnostic {
  DiagnosticSeverity severity = DiagnosticSeverity::Error; ///< Severity level.
  Code code;                                               ///< What was found, e.g. `Code::L0001`.
  std::string message;              ///< Primary human-readable error message.
  source::SourceSpan span;          ///< Offending source span to highlight.
  std::string hint;                 ///< Optional actionable remediation hint.
  std::vector<RelatedSpan> related; ///< Optional secondary spans and notes.
};

/// @brief Accumulates compiler diagnostics without writing directly to I/O streams.
class DiagnosticEngine {
public:
  /// @brief Constructs an engine with an optional error cap.
  /// @param max_errors Maximum errors stored before dropping further errors (`0` = unlimited).
  explicit DiagnosticEngine(std::size_t max_errors = 0) noexcept;

  /// @brief Records a pre-constructed Diagnostic, respecting `max_errors`.
  /// @param diag Diagnostic value to append.
  void report(Diagnostic diag);

  /// @brief Records a diagnostic; `codes.def` says whether it is an error.
  /// @param code What was found.
  /// @param message Human-readable description of this case.
  /// @param span Source span to highlight.
  /// @param hint Optional suggestion printed below the snippet.
  void report(Code code, std::string message, source::SourceSpan span, std::string hint = {});

  /// @brief Reports whether any Error diagnostics have been recorded.
  /// @return `true` if error_count() is non-zero.
  [[nodiscard]] bool has_errors() const noexcept {
    return error_count_ > 0;
  }

  /// @brief Returns the number of recorded Error diagnostics.
  /// @return Total error count.
  [[nodiscard]] std::size_t error_count() const noexcept {
    return error_count_;
  }

  /// @brief Returns the number of recorded Warning diagnostics.
  /// @return Total warning count.
  [[nodiscard]] std::size_t warning_count() const noexcept {
    return warning_count_;
  }

  /// @brief Returns all accumulated diagnostics in emission order.
  /// @return Immutable reference to the diagnostic list.
  [[nodiscard]] const std::vector<Diagnostic>& diagnostics() const noexcept {
    return diagnostics_;
  }

  /// @brief Clears all stored diagnostics and resets severity counters.
  void clear() noexcept;

private:
  std::size_t max_errors_;
  std::size_t error_count_ = 0;
  std::size_t warning_count_ = 0;
  std::vector<Diagnostic> diagnostics_;
};

/// @brief Converts a DiagnosticSeverity to its lowercase label.
/// @param severity Severity value to convert.
/// @return Static string view (`"note"`, `"warning"`, or `"error"`).
[[nodiscard]] std::string_view to_string(DiagnosticSeverity severity) noexcept;

/// @brief Shortens @p text in the middle when it exceeds @p max_chars Unicode code points.
/// @param text UTF-8 text to display.
/// @param max_chars Maximum code points to keep (including the `"..."` marker; at least 7).
/// @return Original text if short enough, or `<head>...<tail>` without splitting UTF-8 code points.
[[nodiscard]] std::string shorten_middle(std::string_view text, std::size_t max_chars = 80);

/// @brief Renders a diagnostic with line numbers, surrounding context, and `^~~~` carets.
/// @param diag Diagnostic to format.
/// @param source SourceBuffer containing the offending lines.
/// @param out Destination output stream.
/// @param context_lines Number of surrounding lines printed before and after the error line.
/// @param lookup_source Optional resolver for secondary spans that belong to another file.
void render_diagnostic(const Diagnostic& diag, const source::SourceBuffer& source,
                       std::ostream& out, std::size_t context_lines = 1,
                       const SourceLookup& lookup_source = {});

/// @brief Writes a diagnostic on one line: `file:line:col: error[S0041]: text`.
/// @param diag Diagnostic to format.
/// @param source File it belongs to.
/// @param out Destination output stream.
/// @param lookup_source Optional resolver for secondary spans that belong to another file.
void render_short(const Diagnostic& diag, const source::SourceBuffer& source, std::ostream& out,
                  const SourceLookup& lookup_source = {});

/// @brief How diagnostics are printed.
enum class ErrorFormat : std::uint8_t {
  Full,  ///< With the source lines around the place, for people.
  Short, ///< One line each, for other programs.
};

} // namespace tulia::diag

#endif // TULIA_DIAG_DIAGNOSTIC_HPP
