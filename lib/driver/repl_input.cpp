/// @file
/// @brief Lexer-backed REPL completeness check (handles raw strings, nested format strings, and
///        nested block comments accurately).

#include "tulia/diag/codes.hpp"
#include "tulia/diag/diagnostic.hpp"
#include "tulia/driver/repl.hpp"
#include "tulia/lexer/lexer.hpp"
#include "tulia/lexer/token.hpp"
#include "tulia/source/source_buffer.hpp"

namespace tulia::driver {

bool ReplSession::is_input_complete(std::string_view src) noexcept {
  const source::SourceBuffer buf("<repl>", std::string(src));
  diag::DiagnosticEngine diags;
  lexer::Lexer lex(buf, diags);

  int brace_depth = 0;
  int paren_depth = 0;
  int bracket_depth = 0;

  while (true) {
    const lexer::Token tok = lex.next_token();
    if (tok.kind == lexer::TokenKind::EndOfFile)
      break;
    switch (tok.kind) {
    case lexer::TokenKind::LBrace:
    case lexer::TokenKind::DotLBrace:
      ++brace_depth;
      break;
    case lexer::TokenKind::RBrace:
      --brace_depth;
      break;
    case lexer::TokenKind::LParen:
      ++paren_depth;
      break;
    case lexer::TokenKind::RParen:
      --paren_depth;
      break;
    case lexer::TokenKind::LBracket:
    case lexer::TokenKind::GenericOpen:
      ++bracket_depth;
      break;
    case lexer::TokenKind::RBracket:
      --bracket_depth;
      break;
    default:
      break;
    }
  }

  if (lex.has_unclosed_block_comment())
    return false;

  for (const auto& d : diags.diagnostics()) {
    // Raw strings (`r#"..."#`) may span multiple lines.
    if (d.code == diag::Code::L0007)
      return false;
    // Interpolated format-string expressions (`f"{...}"`) may span multiple lines.
    if (d.code == diag::Code::L0004 && d.message == "unterminated format string expression")
      return false;
  }

  return brace_depth <= 0 && paren_depth <= 0 && bracket_depth <= 0;
}

} // namespace tulia::driver
