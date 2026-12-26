/// @file
/// @brief AST match pattern node definitions.

#ifndef SLANG_AST_PATTERNS_HPP
#define SLANG_AST_PATTERNS_HPP

#include "slang/ast/fwd.hpp"
#include "slang/bigint/bigint.hpp"
#include "slang/source/source_buffer.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <variant>

namespace slang::ast {

/// @brief Wildcard pattern (`_`).
struct WildcardPattern {};

/// @brief Integer literal pattern (`42`, `0xFF`).
struct IntPattern {
  std::string_view raw; ///< Raw numeric literal text (may start with `'-'`).
  BigInt value;         ///< Parsed arbitrary-precision value (empty when `is_deferred` is true).
  bool is_deferred =
      false; ///< True for oversized literals whose `BigInt::parse` is deferred to sema.

  /// @brief Returns the exact `BigInt` value, parsing `raw` on demand if `is_deferred` is set.
  /// @return Parsed arbitrary-precision value.
  [[nodiscard]] BigInt parsed_value() const {
    if (!is_deferred)
      return value;
    const bool neg = raw.starts_with('-');
    const BigInt mag = BigInt::parse(neg ? raw.substr(1) : raw).value_or(BigInt{});
    return neg ? -mag : mag;
  }
};

/// @brief Character literal pattern (`'a'`).
struct CharPattern {
  std::uint32_t codepoint = 0; ///< Unicode scalar code point.
  std::string_view utf8;       ///< UTF-8 encoded scalar bytes.
};

/// @brief String literal pattern (`"ok"`).
struct StringPattern {
  std::string_view value; ///< Decoded string payload.
};

/// @brief Boolean literal pattern (`true` / `false`).
struct BoolPattern {
  bool value = false; ///< Boolean value.
};

/// @brief Identifier binding or enum variant destructuring pattern (`Option.Some(x)`).
struct PathPattern {
  std::span<std::string_view> path;      ///< 1 or 2 path segments (`name` or `Enum.Variant`).
  std::span<const Pattern*> subpatterns; ///< Optional payload sub-patterns.
  bool has_parens = false;               ///< Distinguishes `Foo()` from bare `Foo`.
};

/// @brief Type-narrowing binding pattern (`x: Type` or `x: Enum.Variant`).
struct TypePattern {
  std::string_view binding;       ///< Bound variable identifier.
  const TypeNode* type = nullptr; ///< Target type or `Enum.Variant` path.
};

/// @brief Variant wrapper for all `match` arm patterns.
struct Pattern {
  /// @brief Variant type enumerating all match pattern kinds.
  using Kind = std::variant<WildcardPattern, IntPattern, CharPattern, StringPattern, BoolPattern,
                            PathPattern, TypePattern>;

  source::SourceSpan span; ///< Source span covering this pattern.
  Kind kind;               ///< Concrete pattern variant.
};

} // namespace slang::ast

#endif // SLANG_AST_PATTERNS_HPP
