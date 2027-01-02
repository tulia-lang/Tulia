#include "tulia/diag/codes.hpp"
#include "tulia/diag/diagnostic.hpp"
#include "tulia/source/source_buffer.hpp"
#include "tulia/support/logger.hpp"
#include "tulia/support/utf8.hpp"

#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>

using namespace tulia::support;
using namespace tulia::source;
using namespace tulia::diag;

TEST_CASE("Logger filters by level and category with zero noise when off", "[support][logger]") {
  std::ostringstream sink;
  Logger logger(
      LoggerConfig{
          .level = LogLevel::Off,
          .categories = LogCategory::All,
          .timestamps = false,
      },
      &sink);

  logger.error(LogCategory::Driver, "should not appear");
  CHECK(sink.str().empty());

  logger.set_config(LoggerConfig{
      .level = LogLevel::Info,
      .categories = LogCategory::Lexer | LogCategory::Driver,
      .timestamps = false,
  });

  logger.debug(LogCategory::Lexer, "debug filtered out");
  logger.info(LogCategory::BigInt, "category filtered out");
  logger.info(LogCategory::Lexer, "lexing started");
  logger.warn(LogCategory::Driver, "retrying input");

  CHECK(sink.str() == "[info][lexer] lexing started\n"
                      "[warn][driver] retrying input\n");
}

TEST_CASE("Logger parses CLI level and filter flags", "[support][logger]") {
  auto lvl = parse_log_level("DEBUG");
  REQUIRE(lvl.has_value());
  CHECK(*lvl == LogLevel::Debug);
  CHECK_FALSE(parse_log_level("verbose").has_value());

  auto filter = parse_log_filter("lexer, parser, sema, hir, module, runtime, codegen");
  REQUIRE(filter.has_value());
  CHECK(has_category(*filter, LogCategory::Lexer));
  CHECK(has_category(*filter, LogCategory::Parser));
  CHECK(has_category(*filter, LogCategory::Sema));
  CHECK(has_category(*filter, LogCategory::Hir));
  CHECK(has_category(*filter, LogCategory::Module));
  CHECK(has_category(*filter, LogCategory::Runtime));
  CHECK(has_category(*filter, LogCategory::Codegen));
  CHECK_FALSE(has_category(*filter, LogCategory::Driver));

  CHECK_FALSE(parse_log_filter("").has_value());
  CHECK_FALSE(parse_log_filter("lexer,bogus").has_value());
}

TEST_CASE("ScopedPhaseTimer emits start and end duration when enabled", "[support][logger]") {
  std::ostringstream sink;
  Logger logger(
      LoggerConfig{
          .level = LogLevel::Debug,
          .categories = LogCategory::Codegen,
      },
      &sink);

  { ScopedPhaseTimer timer(&logger, LogCategory::Codegen, "ir_verify"); }

  const std::string output = sink.str();
  CHECK(output.contains("[debug][codegen] begin ir_verify\n"));
  CHECK(output.contains("[debug][codegen] end ir_verify ("));
  CHECK(output.contains(" us)\n"));
}

TEST_CASE("SourceBuffer computes lines and byte offsets accurately", "[source][buffer]") {
  SourceBuffer buf("sample.tul", "const x = 1;\r\nconst y = \"abc\";\nreturn x;");
  CHECK(buf.name() == "sample.tul");
  CHECK(buf.line_count() == 3);
  CHECK(buf.line_text(1) == "const x = 1;");
  CHECK(buf.line_text(2) == "const y = \"abc\";");
  CHECK(buf.line_text(3) == "return x;");
  CHECK(buf.line_text(4).empty());

  // Start of line 2 ("const y...") is after "const x = 1;\r\n" -> 14 bytes
  const SourceLocation loc2 = buf.location_for_offset(14);
  CHECK(loc2.line == 2);
  CHECK(loc2.column == 1);
  CHECK(loc2.offset == 14);

  const SourceLocation loc3 = buf.location_for_offset(24); // '"' in line 2
  CHECK(loc3.line == 2);
  CHECK(loc3.column == 11);
}

TEST_CASE("DiagnosticEngine and renderer highlight source context with carets", "[diag]") {
  SourceBuffer buf("example.tul", "const x = 42;\n"
                                  "\tconst s = \"hello;\n"
                                  "return x;\n");

  DiagnosticEngine engine;
  engine.report(Code::L0004, "unterminated string literal",
                SourceSpan{SourceLocation{2, 12, 25}, 6},
                "add a closing '\"' before the end of the line");
  REQUIRE(engine.has_errors());
  CHECK(engine.error_count() == 1);

  std::ostringstream out;
  render_diagnostic(engine.diagnostics().front(), buf, out, 1);
  CHECK(out.str() == "error[L0004]: unterminated string literal\n"
                     "  --> example.tul:2:12\n"
                     "   |\n"
                     " 1 | const x = 42;\n"
                     " 2 | \tconst s = \"hello;\n"
                     "   | \t          ^~~~~~\n"
                     " 3 | return x;\n"
                     "   |\n"
                     "   = hint: add a closing '\"' before the end of the line\n");
}

TEST_CASE("The short format is one line for each diagnostic", "[diag]") {
  const SourceBuffer buf("example.tul", "one\ntwo\n");
  const auto render = [&buf](DiagnosticSeverity severity, std::string message, SourceSpan span) {
    std::ostringstream out;
    render_short(Diagnostic{.severity = severity,
                            .code = Code::S0041,
                            .message = std::move(message),
                            .span = span,
                            .hint = "not shown",
                            .related = {}},
                 buf, out);
    return out.str();
  };
  CHECK(
      render(DiagnosticSeverity::Error, "first\nsecond", SourceSpan{SourceLocation{2, 3, 6}, 1}) ==
      "example.tul:2:3: error[S0041]: first second\n");
  CHECK(render(DiagnosticSeverity::Warning, "no place", SourceSpan{}) ==
        "example.tul:1:1: warning[S0041]: no place\n");
}

TEST_CASE("Every code is found by its name", "[diag]") {
  for (const CodeInfo& entry : all_codes()) {
    CHECK(find_code(entry.name) == entry.code);
    CHECK(&info(entry.code) == &entry);
    CHECK_FALSE(entry.title.empty());
    CHECK_FALSE(entry.title.contains('\''));
    CHECK(entry.name.starts_with("RT") == (entry.kind == CodeKind::Trap));
  }
  for (const auto& retired : tulia::diag::retired_codes()) {
    INFO(retired.name);
    CHECK_FALSE(find_code(retired.name).has_value());
  }
  CHECK_FALSE(find_code("S9999").has_value());
  CHECK_FALSE(find_code("").has_value());
}

TEST_CASE("Secondary spans and spanless notes render in full and short formats", "[diag]") {
  const SourceBuffer main_buf("main.tul",
                              "fun main() {\n"
                              "    const a = .{ x: 1 };\n"
                              "    const b: i64 = a;\n"
                              "}\n",
                              0);
  const SourceBuffer other_buf("net.tul",
                               "pub fun connect(host: str, port: u16 = 443, ...opts: i64) {}\n", 1);

  const auto lookup = [&](std::uint32_t file_id) -> const SourceBuffer* {
    if (file_id == 0)
      return &main_buf;
    if (file_id == 1)
      return &other_buf;
    return nullptr;
  };

  Diagnostic diag{
      .severity = DiagnosticSeverity::Error,
      .code = Code::S0010,
      .message = "cannot initialize `b` of type `i64` with `{ x: i64 }`",
      .span = SourceSpan{SourceLocation{3, 20, 56, 0}, 1},
      .hint = "extract the field with `a.x` or change the type of `b` to `{ x: i64 }`",
      .related =
          {
              RelatedSpan{
                  .span = SourceSpan{SourceLocation{3, 14, 50, 0}, 3},
                  .message = "expected `i64` because of this annotation",
              },
              RelatedSpan{
                  .span = SourceSpan{SourceLocation{1, 9, 8, 1}, 7},
                  .message = "`connect` has signature `fun connect(host: str, port: u16 = 443, "
                             "...opts: i64)`",
              },
              RelatedSpan{
                  .span = std::nullopt,
                  .message = "`sync.Atomic` has signature `fun new(initial: T) -> Atomic![T]`",
              },
          },
  };

  std::ostringstream full_out;
  render_diagnostic(diag, main_buf, full_out, 0, lookup);
  CHECK(full_out.str() ==
        "error[S0010]: cannot initialize `b` of type `i64` with `{ x: i64 }`\n"
        "  --> main.tul:3:20\n"
        "   |\n"
        " 3 |     const b: i64 = a;\n"
        "   |                    ^\n"
        "note: expected `i64` because of this annotation\n"
        "  --> main.tul:3:14\n"
        "   |\n"
        " 3 |     const b: i64 = a;\n"
        "   |              ---\n"
        "note: `connect` has signature `fun connect(host: str, port: u16 = 443, ...opts: i64)`\n"
        "  --> net.tul:1:9\n"
        "   |\n"
        " 1 | pub fun connect(host: str, port: u16 = 443, ...opts: i64) {}\n"
        "   |         -------\n"
        "   = note: `sync.Atomic` has signature `fun new(initial: T) -> Atomic![T]`\n"
        "   |\n"
        "   = hint: extract the field with `a.x` or change the type of `b` to `{ x: i64 }`\n");

  std::ostringstream short_out;
  render_short(diag, main_buf, short_out, lookup);
  CHECK(short_out.str() ==
        "main.tul:3:20: error[S0010]: cannot initialize `b` of type `i64` with `{ x: i64 }`\n"
        "main.tul:3:14: note: expected `i64` because of this annotation\n"
        "net.tul:1:9: note: `connect` has signature `fun connect(host: str, port: u16 = 443, "
        "...opts: i64)`\n"
        "main.tul:3:20: note: `sync.Atomic` has signature `fun new(initial: T) -> Atomic![T]`\n");
}

TEST_CASE("Long diagnostic lines and spans are truncated cleanly on UTF-8 boundaries", "[diag]") {
  // Build a line with >100 multi-byte UTF-8 characters before and after a highlighted token.
  std::string left;
  for (int i = 0; i < 100; ++i)
    left += "é";
  std::string right;
  for (int i = 0; i < 100; ++i)
    right += "Ω";
  const std::string line = left + "BAD" + right;
  const std::string ctx(300, 'c');
  const SourceBuffer buf("wide.tul", ctx + "\n" + line + "\n" + ctx + "\n");

  const std::size_t col = left.size() + 1; // 1-based byte column as SourceLocation uses
  Diagnostic diag{.severity = DiagnosticSeverity::Error,
                  .code = Code::S0006,
                  .message = "unknown name 'BAD'",
                  .span = SourceSpan{SourceLocation{2, col, ctx.size() + 1 + left.size()}, 3},
                  .hint = {},
                  .related = {}};

  std::ostringstream out;
  render_diagnostic(diag, buf, out, 1);
  const std::string rendered = out.str();
  // True file line & column preserved.
  CHECK(rendered.contains("--> wide.tul:2:" + std::to_string(col)));
  // Highlighted token appears surrounded by ellipsis markers, and output stays compact.
  CHECK(rendered.contains("..."));
  CHECK(rendered.contains("BAD"));
  CHECK(rendered.contains("^~~"));
  CHECK(rendered.size() < 1200);
  // Every byte sequence in the rendered snippet must remain valid UTF-8.
  CHECK_FALSE(tulia::support::find_invalid_utf8(rendered).has_value());

  // Long span (>80 code points) is shortened in the middle.
  const std::string long_span(200, 'x');
  const SourceBuffer span_buf("span.tul", "const " + long_span + " = 1;\n");
  Diagnostic span_diag{.severity = DiagnosticSeverity::Error,
                       .code = Code::L0012,
                       .message = "too long",
                       .span = SourceSpan{SourceLocation{1, 7, 6}, 200},
                       .hint = {},
                       .related = {}};
  std::ostringstream span_out;
  render_diagnostic(span_diag, span_buf, span_out, 0);
  CHECK(span_out.str().contains("..."));
  CHECK(span_out.str().size() < 400);
  CHECK(shorten_middle("short", 80) == "short");
  CHECK(shorten_middle(long_span, 20).size() == 20);
}
