/// @file
/// @brief Implementation of REPL declaration metadata, dependency graph, and ABI summary helpers.

#include "repl_decls.hpp"

#include "tulia/ast/declarations.hpp"
#include "tulia/ast/import_path.hpp"
#include "tulia/diag/diagnostic.hpp"
#include "tulia/hir/module.hpp"
#include "tulia/parser/parser.hpp"
#include "tulia/source/source_buffer.hpp"
#include "tulia/support/format.hpp"

#include <cctype>
#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace tulia::driver::repl {

namespace {

/// @brief Trims leading and trailing ASCII whitespace.
/// @param sv Input view.
/// @return Trimmed view.
std::string_view trim_ws(std::string_view sv) noexcept {
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0)
    sv.remove_prefix(1);
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0)
    sv.remove_suffix(1);
  return sv;
}

/// @brief Returns `true` if @p c can appear inside a Tulia identifier.
/// @param c Character.
/// @return `true` for ASCII alphanumeric or `_`, and for the bytes of characters beyond ASCII.
bool is_ident_char(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalnum(u) != 0 || c == '_' || u >= 0x80U;
}

} // namespace

std::optional<ReplDecl> inspect_repl_decl(std::string_view src) {
  const source::SourceBuffer buf("<repl:decl>", std::string(src));
  diag::DiagnosticEngine diags;
  parser::Parser p(buf, diags);
  const auto parsed = p.parse_program();
  if (diags.has_errors() || parsed.program.items.size() != 1 || parsed.program.items[0] == nullptr)
    return std::nullopt;

  ReplDecl decl;
  decl.source = std::string(src);
  for (const std::string_view id : parsed.program.names)
    decl.deps.emplace(id);

  bool ok = false;
  std::visit(
      [&](const auto& d) {
        using D = std::decay_t<decltype(d)>;
        if constexpr (std::is_same_v<D, ast::FunDecl>) {
          decl.kind = DeclKind::Fun;
          decl.is_generic = !d.generics.empty();
          if (!d.owner.empty()) {
            decl.name = support::format("{}.{}", d.owner, d.name);
            decl.deps.emplace(d.owner);
          } else {
            decl.name = std::string(d.name);
          }
          ok = !decl.name.empty();
        } else if constexpr (std::is_same_v<D, ast::StructDecl>) {
          decl.kind = DeclKind::Struct;
          decl.name = std::string(d.name);
          decl.is_generic = !d.generics.empty();
          ok = !decl.name.empty();
        } else if constexpr (std::is_same_v<D, ast::EnumDecl>) {
          decl.kind = DeclKind::Enum;
          decl.name = std::string(d.name);
          decl.is_generic = !d.generics.empty();
          ok = !decl.name.empty();
        } else if constexpr (std::is_same_v<D, ast::InterfaceDecl>) {
          decl.kind = DeclKind::Interface;
          decl.name = std::string(d.name);
          decl.is_generic = !d.generics.empty();
          ok = !decl.name.empty();
        } else if constexpr (std::is_same_v<D, ast::TypeAliasDecl>) {
          decl.kind = DeclKind::TypeAlias;
          decl.name = std::string(d.name);
          ok = !decl.name.empty();
        } else if constexpr (std::is_same_v<D, ast::ConstDecl>) {
          decl.kind = DeclKind::Const;
          decl.name = std::string(d.name);
          ok = !decl.name.empty();
        }
      },
      parsed.program.items[0]->kind);

  if (!ok)
    return std::nullopt;
  decl.deps.erase(decl.name);
  return decl;
}

std::vector<ReplImport> inspect_repl_imports(std::string_view src) {
  const source::SourceBuffer buf("<repl:import>", std::string(src));
  diag::DiagnosticEngine diags;
  parser::Parser p(buf, diags);
  const auto parsed = p.parse_program();
  std::vector<ReplImport> imports;
  for (const ast::ImportDecl& import : parsed.program.imports) {
    const std::string as =
        import.alias.empty() ? std::string{} : support::format(" as {}", import.alias);
    imports.push_back(ReplImport{
        .source = support::format("import \"{}\"{};", import.path, as),
        .path = std::string(import.path),
        .name = std::string(import.alias.empty() ? ast::last_import_segment(import.path)
                                                 : import.alias),
    });
  }
  return imports;
}

std::optional<FnAbiSummary> extract_fn_summary(const hir::HirModule& mod, std::string_view name) {
  for (const hir::HirFunction& fn : mod.functions) {
    if (!fn.module.empty() || hir::source_name(fn.name) != name)
      continue;
    std::string sig = "(";
    for (std::size_t i = 0; i < fn.params.size(); ++i) {
      if (i > 0)
        sig += ", ";
      sig += mod.types.to_string(fn.locals[fn.params[i]].type);
    }
    sig += ") -> ";
    sig += mod.types.to_string(fn.ret_type);
    return FnAbiSummary{
        .signature = std::move(sig),
        .allocates = fn.allocates,
        .is_suspending = fn.is_suspending,
        .waits = fn.waits,
        .has_loop = fn.has_loop,
        .hides_region = fn.hides_region,
        .hides_one_coroutine = fn.hides_one_coroutine,
        .hides_destructor = fn.hides_destructor,
        .no_capture_params = fn.no_capture_params,
    };
  }
  return std::nullopt;
}

std::vector<std::size_t> transitive_dependents(const std::vector<ReplDecl>& decls,
                                               const std::set<std::string>& roots) {
  std::set<std::string> affected = roots;
  std::set<std::size_t> visited;
  bool changed = true;
  while (changed) {
    changed = false;
    for (std::size_t i = 0; i < decls.size(); ++i) {
      if (visited.contains(i) || roots.contains(decls[i].name))
        continue;
      bool hits = false;
      for (const std::string& dep : decls[i].deps) {
        if (affected.contains(dep)) {
          hits = true;
          break;
        }
      }
      if (hits) {
        visited.insert(i);
        affected.insert(decls[i].name);
        changed = true;
      }
    }
  }
  return {visited.begin(), visited.end()};
}

bool type_mentions_any(std::string_view type_str, const std::set<std::string>& names) {
  if (names.empty())
    return false;
  std::size_t i = 0;
  while (i < type_str.size()) {
    if (!is_ident_char(type_str[i])) {
      ++i;
      continue;
    }
    const std::size_t start = i;
    while (i < type_str.size() && is_ident_char(type_str[i]))
      ++i;
    const std::string_view tok = type_str.substr(start, i - start);
    if (names.contains(std::string(tok)))
      return true;
  }
  return false;
}

std::expected<std::vector<std::string>, std::string> parse_forget_names(std::string_view arg) {
  std::vector<std::string> names;
  std::size_t pos = 0;
  while (pos <= arg.size()) {
    const std::size_t comma = arg.find(',', pos);
    const std::string_view item =
        trim_ws(comma == std::string_view::npos ? arg.substr(pos) : arg.substr(pos, comma - pos));
    if (item.empty())
      return std::unexpected("expected a name in '@forget'");
    for (const char c : item) {
      if (!is_ident_char(c) && c != '.')
        return std::unexpected(support::format("invalid name '{}' in '@forget'", item));
    }
    names.emplace_back(item);
    if (comma == std::string_view::npos)
      break;
    pos = comma + 1;
  }
  if (names.empty())
    return std::unexpected("'@forget' requires at least one name");
  return names;
}

} // namespace tulia::driver::repl
