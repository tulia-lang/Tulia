/// @file
/// @brief Helpers shared by the files of the parser.

#ifndef TULIA_LIB_PARSER_PARSER_INTERNAL_HPP
#define TULIA_LIB_PARSER_PARSER_INTERNAL_HPP

#include "tulia/ast/arena.hpp"
#include "tulia/ast/operators.hpp"
#include "tulia/ast/statements.hpp"
#include "tulia/lexer/token.hpp"
#include "tulia/source/source_buffer.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace tulia::parser {

/// @brief Merges two source spans into a single span covering [start, end].
/// @param start Beginning location.
/// @param end Ending span.
/// @return Combined SourceSpan.
inline source::SourceSpan merge_span(source::SourceLocation start,
                                     source::SourceSpan end) noexcept {
  const std::size_t end_off = end.start.offset + end.length;
  const std::size_t len = end_off > start.offset ? (end_off - start.offset) : 1;
  return source::SourceSpan{start, len};
}

/// @brief Puts a statement into the tree.
/// @param arena Keeps the statement.
/// @param span What it covers in the source.
/// @param kind What it does.
/// @return The statement.
inline const ast::Stmt* make_stmt(ast::BumpArena& arena, source::SourceSpan span,
                                  const ast::Stmt::Kind& kind) {
  return arena.make<ast::Stmt>(ast::Stmt{.span = span, .kind = kind});
}

/// @brief Finds the assignment that a token stands for.
/// @param kind Kind of the token.
/// @return The operator, or nothing when the token assigns nothing.
std::optional<ast::AssignOp> assignment_operator(lexer::TokenKind kind) noexcept;

/// @brief Decodes the first UTF-8 scalar code point from @p utf8.
/// @param utf8 Valid UTF-8 encoded character bytes.
/// @return Decoded Unicode scalar value.
inline std::uint32_t decode_utf8_scalar(std::string_view utf8) noexcept {
  if (utf8.empty())
    return 0;
  const auto b0 = static_cast<unsigned char>(utf8[0]);
  if (b0 < 0x80U || utf8.size() == 1)
    return b0;
  if ((b0 & 0xE0U) == 0xC0U && utf8.size() >= 2) {
    return ((static_cast<std::uint32_t>(b0 & 0x1FU)) << 6U) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(utf8[1]) & 0x3FU);
  }
  if ((b0 & 0xF0U) == 0xE0U && utf8.size() >= 3) {
    return ((static_cast<std::uint32_t>(b0 & 0x0FU)) << 12U) |
           ((static_cast<std::uint32_t>(static_cast<unsigned char>(utf8[1]) & 0x3FU)) << 6U) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(utf8[2]) & 0x3FU);
  }
  if ((b0 & 0xF8U) == 0xF0U && utf8.size() >= 4) {
    return ((static_cast<std::uint32_t>(b0 & 0x07U)) << 18U) |
           ((static_cast<std::uint32_t>(static_cast<unsigned char>(utf8[1]) & 0x3FU)) << 12U) |
           ((static_cast<std::uint32_t>(static_cast<unsigned char>(utf8[2]) & 0x3FU)) << 6U) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(utf8[3]) & 0x3FU);
  }
  return b0;
}

} // namespace tulia::parser

#endif // TULIA_LIB_PARSER_PARSER_INTERNAL_HPP
