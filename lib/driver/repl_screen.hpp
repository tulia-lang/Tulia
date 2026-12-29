/// @file
/// @brief Single event interface between the REPL engine and any screen renderer.

#ifndef TULIA_LIB_DRIVER_REPL_SCREEN_HPP
#define TULIA_LIB_DRIVER_REPL_SCREEN_HPP

#include <istream>
#include <optional>
#include <ostream>
#include <string>
#include <variant>

namespace tulia::driver::repl {

/// @brief One complete line of user input read by the screen.
struct InputLine {
  std::string text; ///< Raw line text without trailing newline.
};

/// @brief Formatted result of evaluating an expression.
struct ResultEvent {
  std::string value; ///< Printed value text (e.g. `"42"` or `"<File>"`).
  std::string type;  ///< Inferred type name (e.g. `"i64"`).
};

/// @brief Asynchronous output produced by user code running in the session process.
struct ProgramOutputEvent {
  bool is_stderr = false; ///< `true` for stderr, `false` for stdout.
  std::string text;       ///< Raw output chunk.
};

/// @brief Compiler or REPL diagnostic message.
struct DiagnosticEvent {
  bool is_error = true; ///< `true` for errors, `false` for warnings.
  std::string rendered; ///< Pre-rendered diagnostic text.
};

/// @brief Lifecycle notification for background tasks (extended in later phases).
struct TaskEvent {
  std::string summary; ///< Human-readable task status summary.
};

/// @brief Informational REPL notice (e.g. session reset, restart, help text).
struct NoticeEvent {
  std::string text; ///< Plain text message.
};

/// @brief Event emitted by the REPL engine to the screen.
using ReplEvent =
    std::variant<ResultEvent, ProgramOutputEvent, DiagnosticEvent, TaskEvent, NoticeEvent>;

/// @brief Abstract screen interface decoupling the REPL engine from terminal rendering.
class ReplScreen {
public:
  virtual ~ReplScreen() = default;

  /// @brief Reads the next line of input, optionally displaying a prompt.
  /// @param continuation `true` when reading a continuation line of an incomplete input.
  /// @return InputLine, or `std::nullopt` on EOF.
  [[nodiscard]] virtual std::optional<InputLine> read_line(bool continuation) = 0;

  /// @brief Renders one REPL event.
  /// @param event Event to display.
  virtual void emit(const ReplEvent& event) = 0;
};

/// @brief Plain line-oriented screen writing to standard `std::ostream` streams.
class PlainReplScreen final : public ReplScreen {
public:
  /// @brief Constructs a plain screen bound to streams.
  /// @param in Input stream.
  /// @param out Standard output stream.
  /// @param err Standard error stream.
  /// @param interactive When `true`, prints `> ` / `... ` prompts; suppressed for piped stdin.
  PlainReplScreen(std::istream& in, std::ostream& out, std::ostream& err, bool interactive)
      : in_(in), out_(out), err_(err), interactive_(interactive) {}

  [[nodiscard]] std::optional<InputLine> read_line(bool continuation) override {
    if (interactive_)
      out_ << (continuation ? "... " : "> ") << std::flush;
    std::string line;
    if (!std::getline(in_, line))
      return std::nullopt;
    return InputLine{.text = std::move(line)};
  }

  void emit(const ReplEvent& event) override {
    std::visit(
        [this](const auto& ev) {
          using T = std::decay_t<decltype(ev)>;
          if constexpr (std::is_same_v<T, ResultEvent>) {
            out_ << ev.value << " : " << ev.type << '\n';
          } else if constexpr (std::is_same_v<T, ProgramOutputEvent>) {
            (ev.is_stderr ? err_ : out_) << ev.text << std::flush;
          } else if constexpr (std::is_same_v<T, DiagnosticEvent>) {
            err_ << ev.rendered;
          } else if constexpr (std::is_same_v<T, TaskEvent>) {
            out_ << ev.summary << '\n';
          } else if constexpr (std::is_same_v<T, NoticeEvent>) {
            out_ << ev.text;
          }
        },
        event);
  }

private:
  std::istream& in_;
  std::ostream& out_;
  std::ostream& err_;
  bool interactive_ = true;
};

} // namespace tulia::driver::repl

#endif // TULIA_LIB_DRIVER_REPL_SCREEN_HPP
