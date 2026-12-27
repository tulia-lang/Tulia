/// @file
/// @brief Analyzes programs given as text, for the tests of the semantic analysis.
#ifndef TULIA_TESTS_SEMA_ANALYZED_SOURCE_HPP
#define TULIA_TESTS_SEMA_ANALYZED_SOURCE_HPP

#include "core_module.hpp"

#include "tulia/diag/codes.hpp"
#include "tulia/diag/diagnostic.hpp"
#include "tulia/hir/module.hpp"
#include "tulia/parser/parser.hpp"
#include "tulia/source/source_buffer.hpp"

#include <string>
#include <utility>

namespace tulia::sema_tests {

using namespace tulia::diag;
using namespace tulia::hir;
using namespace tulia::parser;
using namespace tulia::source;

inline HirModule analyze_src(std::string src, DiagnosticEngine& diag) {
  SourceBuffer buf("sema_test.tul", std::move(src));
  Parser parser(buf, diag);
  auto parsed = parser.parse_program();
  return analyze_with_core("test_mod", parsed.program, diag);
}

/// @brief Analyzes a program that must be rejected.
/// @return Codes of its errors in order, separated by spaces.
inline std::string error_codes(const std::string& src) {
  DiagnosticEngine diag;
  (void)analyze_src(src, diag);
  std::string codes;
  for (const auto& d : diag.diagnostics())
    if (d.severity == tulia::diag::DiagnosticSeverity::Error)
      codes += (codes.empty() ? "" : " ") + std::string(to_string(d.code));
  return codes;
}

/// @brief Wraps statements in a function without a return type.
inline std::string in_fun(const std::string& body) {
  return "fun f() { " + body + " }";
}

} // namespace tulia::sema_tests

#endif // TULIA_TESTS_SEMA_ANALYZED_SOURCE_HPP
