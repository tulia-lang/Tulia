/// @file
/// @brief Reports private functions, methods, types and constants that nothing in their module uses
///        (`W0006`, `W0007`), and parameters that a private function never reads (`W0008`).

#include "unused_names.hpp"

#include "slice_methods.hpp"

#include "tulia/ast/declarations.hpp"
#include "tulia/ast/expressions.hpp"
#include "tulia/diag/codes.hpp"
#include "tulia/hir/items.hpp"
#include "tulia/support/format.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <variant>
#include <vector>

namespace tulia::sema {

using diag::Code;

namespace {

/// @brief Methods that the language calls without their name being written.
constexpr std::array<std::string_view, 6> kImplicitMethods{"new", "drop", "next",
                                                           "fmt", "repr", "relocate"};

/// @brief Items of `std` that the compiler calls by their full name, so that no source writes them.
constexpr std::array<std::string_view, 54> kCompilerUses{"std/core.text_of",
                                                         "std/core.OwnedObject",
                                                         "std/core.Option.unwrap_next",
                                                         "std/json.write_value",
                                                         "std/json.write_option",
                                                         "std/json.write_map",
                                                         "std/json.write_string_map",
                                                         "std/core.text_get",
                                                         "std/core.text_is_boundary",
                                                         "std/core.text_char_start",
                                                         "std/core.text_is_empty",
                                                         "std/core.text_find",
                                                         "std/core.text_find_char",
                                                         "std/core.text_rfind",
                                                         "std/core.text_rfind_char",
                                                         "std/core.text_contains",
                                                         "std/core.text_contains_char",
                                                         "std/core.text_starts_with",
                                                         "std/core.text_starts_with_char",
                                                         "std/core.text_ends_with",
                                                         "std/core.text_ends_with_char",
                                                         "std/core.text_strip_prefix",
                                                         "std/core.text_strip_prefix_char",
                                                         "std/core.text_strip_suffix",
                                                         "std/core.text_strip_suffix_char",
                                                         "std/core.text_split_once",
                                                         "std/core.text_split_once_char",
                                                         "std/core.text_rsplit_once",
                                                         "std/core.text_rsplit_once_char",
                                                         "std/core.text_trim",
                                                         "std/core.text_trim_start",
                                                         "std/core.text_trim_end",
                                                         "std/core.text_trim_ascii",
                                                         "std/core.text_trim_ascii_start",
                                                         "std/core.text_trim_ascii_end",
                                                         "std/core.text_split_ws",
                                                         "std/core.text_split_one",
                                                         "std/core.text_split_char",
                                                         "std/core.text_split_many",
                                                         "std/core.text_lines",
                                                         "std/core.text_replace",
                                                         "std/core.text_as_ascii_caseless",
                                                         "std/core.text_as_caseless",
                                                         "std/core.text_to_ascii_lower",
                                                         "std/core.text_to_ascii_upper",
                                                         "std/core.text_to_lower",
                                                         "std/core.text_to_upper",
                                                         "std/core.int_from_str",
                                                         "std/core.f64_from_str",
                                                         "std/core.f32_from_str",
                                                         "std/core.bigint_from_str",
                                                         "std/core.bigrat_from_str",
                                                         "std/core.bigfloat_from_str",
                                                         "std/time.wait_timeout"};

/// @brief Tells whether the compiler calls an item of `std` without its name being written.
/// @param name Canonical name of the item.
/// @return `true` for these items.
bool is_used_by_compiler(std::string_view name) {
  return std::ranges::contains(kCompilerUses, name) || SliceMethods::is_held_by(name);
}

/// @brief One declaration that may be unused.
struct Candidate {
  Code code;               ///< `W0006`, `W0007` or `W0008`.
  std::string_view what;   ///< `function`, `type`, `field` and so on.
  std::string_view name;   ///< The name as declared.
  std::string shown;       ///< The name in the message, such as `Point.area`.
  source::SourceSpan span; ///< Where the name is declared.
};

/// @brief Tells whether a function may never be reported as unused.
/// @param fun The function.
/// @param interface_methods Names of the methods of every interface.
/// @return `true` for `pub`, `main`, tests, `extern`, operators, and the methods that the language
///         or an interface calls.
bool always_used(const ast::FunDecl& fun, const std::set<std::string_view>& interface_methods) {
  return fun.is_pub || fun.is_extern || fun.body == nullptr || fun.name == "main" ||
         fun.name.starts_with('_') || fun.name.contains(' ') ||
         std::ranges::contains(kImplicitMethods, fun.name) ||
         interface_methods.contains(fun.name) ||
         std::ranges::any_of(fun.attrs, [](const ast::Attribute& mark) {
           return mark.name == "test" || mark.name == "intrinsic";
         });
}

/// @brief Collects the declarations of one module that may be unused.
/// @param programs The files of the module.
/// @param interface_methods Names of the methods of every interface.
/// @return The candidates, and for each name how often a declaration writes it.
std::pair<std::vector<Candidate>, std::map<std::string_view, std::uint32_t>>
collect(std::span<const ast::Program* const> programs,
        const std::set<std::string_view>& interface_methods) {
  std::vector<Candidate> found;
  std::map<std::string_view, std::uint32_t> declared;
  const auto add = [&](Code code, std::string_view what, std::string_view name, std::string shown,
                       source::SourceSpan span, bool exempt) {
    ++declared[name];
    if (!exempt && !name.starts_with('_') && !name.empty())
      found.push_back({code, what, name, std::move(shown), span});
  };
  const auto methods = [&](std::string_view owner, std::span<const ast::FunDecl* const> list) {
    for (const ast::FunDecl* m : list)
      add(Code::W0006, "method", m->name, support::format("{}.{}", owner, m->name), m->name_span,
          always_used(*m, interface_methods));
  };
  for (const ast::Program* prog : programs) {
    for (const ast::Item* item : prog->items) {
      if (item == nullptr)
        continue;
      std::visit(
          [&](const auto& d) {
            using D = std::decay_t<decltype(d)>;
            if constexpr (std::is_same_v<D, ast::FunDecl>) {
              const bool is_method = !d.owner.empty();
              add(Code::W0006, is_method ? "method" : "function", d.name,
                  is_method ? support::format("{}.{}", d.owner, d.name) : std::string(d.name),
                  d.name_span, always_used(d, interface_methods));
            } else if constexpr (std::is_same_v<D, ast::StructDecl>) {
              add(Code::W0006, "type", d.name, std::string(d.name), d.name_span, d.is_pub);
              // Fields are not reported: `==`, `<=>`, hashes and the derived JSON read them where
              // no name is written.
              methods(d.name, d.methods);
            } else if constexpr (std::is_same_v<D, ast::EnumDecl>) {
              add(Code::W0006, "type", d.name, std::string(d.name), d.name_span, d.is_pub);
              methods(d.name, d.methods);
            } else if constexpr (std::is_same_v<D, ast::InterfaceDecl>) {
              // Its methods are declared by the types that fit it.
              add(Code::W0006, "interface", d.name, std::string(d.name), d.name_span, d.is_pub);
            } else if constexpr (std::is_same_v<D, ast::TypeAliasDecl>) {
              add(Code::W0006, "type", d.name, std::string(d.name), d.name_span, d.is_pub);
            } else if constexpr (std::is_same_v<D, ast::ConstDecl>) {
              add(Code::W0007, "constant", d.name, std::string(d.name), d.name_span, d.is_pub);
            }
          },
          item->kind);
    }
  }
  return {std::move(found), std::move(declared)};
}

} // namespace

void UnusedNames::note_params(const ast::FunDecl& decl, const HirFunction& fn) {
  if (fn.name.contains('$') || decl.params.size() != fn.params.size() || sema_.diag_.has_errors())
    return;
  std::set<std::string_view> interface_methods;
  if (!decl.is_pub)
    for (const auto& [_, owner] : sema_.interface_decls_)
      for (const ast::FunDecl* m : owner->methods)
        interface_methods.insert(m->name);
  if (always_used(decl, interface_methods))
    return;
  std::unordered_set<std::string_view> used_in_later_defaults;
  std::vector<std::size_t> unused_indices;
  for (std::size_t i = decl.params.size(); i-- > 0;) {
    const ast::Param& param = decl.params[i];
    const ScopeLocal& local = sema_.local_states_[fn.params[i]];
    if (!param.is_self && !local.used && !param.name.starts_with('_') &&
        !used_in_later_defaults.contains(param.name)) {
      unused_indices.push_back(i);
    }
    for (const std::string_view name : param.default_names)
      used_in_later_defaults.insert(name);
  }
  // Reported once the whole module is known: passed as a value, the function has the signature
  // that its receiver asks for.
  for (std::size_t k = unused_indices.size(); k-- > 0;) {
    const ast::Param& param = decl.params[unused_indices[k]];
    sema_.unused_params_.emplace_back(fn.name, std::string(param.name), param.name_span);
  }
}

void UnusedNames::report(std::span<const ast::Program* const> programs,
                         std::span<const ImportedModule> imports,
                         std::span<const std::string> names_elsewhere) {
  // Beside an error, what is unused is rarely news, and never shown.
  if (sema_.diag_.has_errors())
    return;
  for (const auto& [fun, param, span] : sema_.unused_params_) {
    if (sema_.fn_values_.contains(fun))
      continue;
    sema_.report_once(Code::W0008, support::format("the parameter '{}' is never used", param), span,
                      support::format("remove it; or call it '_{}' if the signature "
                                      "must stay",
                                      param));
  }
  if (sema_.repl_ctx_ != nullptr)
    return;
  std::set<std::string_view> interface_methods;
  for (const auto& [_, decl] : sema_.interface_decls_)
    for (const ast::FunDecl* m : decl->methods)
      interface_methods.insert(m->name);

  const auto check = [&](std::span<const ast::Program* const> files,
                         std::span<const std::string> test_names, const std::string& module) {
    auto [found, declared] = collect(files, interface_methods);
    // A name counts as used when it is written more often than declared:
    // a call, a type, a field read, or a test that names it. Others that share the name count too,
    // so some unused names stay unseen, but a used one is never reported.
    std::map<std::string_view, std::uint32_t> written;
    for (const ast::Program* prog : files)
      for (std::size_t i = 0; i < prog->names.size(); ++i)
        written[prog->names[i]] += prog->name_counts[i];
    for (const Candidate& c : found) {
      if (written[c.name] > declared[c.name] || std::ranges::binary_search(test_names, c.name) ||
          is_used_by_compiler(support::format("{}.{}", module, c.shown)))
        continue;
      sema_.diag_.report(c.code, support::format("the {} '{}' is never used", c.what, c.shown),
                         c.span,
                         support::format("remove it; or call it '_{}' if it is "
                                         "kept on purpose",
                                         c.name));
    }
  };
  check(programs, names_elsewhere, sema_.mod_.name);
  for (const ImportedModule& imported : imports)
    check(imported.programs, imported.test_names, imported.canonical_name);
}

} // namespace tulia::sema
