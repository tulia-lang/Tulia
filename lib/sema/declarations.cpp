/// @file
/// @brief Finds the declarations of a module and makes them known by name.

#include "tulia/ast/declarations.hpp"

#include "bounds.hpp"
#include "constants.hpp"
#include "module_analyzer.hpp"
#include "name_case.hpp"
#include "outside_methods.hpp"
#include "syntax_queries.hpp"

#include "tulia/ast/import_path.hpp"
#include "tulia/ast/types.hpp"
#include "tulia/diag/codes.hpp"
#include "tulia/hir/items.hpp"
#include "tulia/support/format.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace tulia::sema {

using namespace tulia::hir;

void ModuleAnalyzer::index_program_items(const ast::Program* prog, std::string_view prefix) {
  if (prog == nullptr)
    return;
  for (const ast::Item* item : prog->items) {
    std::visit(
        [this, prefix, prog](const auto& decl) {
          using T = std::decay_t<decltype(decl)>;
          if constexpr (std::is_same_v<T, ast::StructDecl>) {
            register_struct_decl(&decl, prefix);
          } else if constexpr (std::is_same_v<T, ast::EnumDecl>) {
            register_enum_decl(&decl, prefix);
          } else if constexpr (std::is_same_v<T, ast::InterfaceDecl>) {
            register_interface_decl(&decl, prefix);
          } else if constexpr (std::is_same_v<T, ast::TypeAliasDecl>) {
            register_alias_decl(&decl, prefix);
          } else if constexpr (std::is_same_v<T, ast::ConstDecl>) {
            register_const_decl(&decl, prefix);
          } else if constexpr (std::is_same_v<T, ast::FunDecl>) {
            if (prog->is_test_file)
              test_files_.insert(decl.span.start.file);
            check_function_marks(decl, prog->is_test_file && decl.owner.empty(),
                                 prefix.starts_with("std/"));
            if (decl.owner.empty())
              register_fun_decl(&decl, prefix);
          }
        },
        item->kind);
  }
}

void ModuleAnalyzer::index_imports(const ast::Program* prog, std::string_view importer) {
  if (prog == nullptr)
    return;
  check_name_cases(*prog, [this](std::string_view name, NameCase wanted, source::SourceSpan span) {
    if (repl_ctx_ != nullptr && wanted == NameCase::UpperSnake)
      return;
    report_once(Code::W0005, support::format("'{}' is not written in {}", name, to_string(wanted)),
                span, support::format("write '{}'", respell(name, wanted)));
  });
  for (const auto& import : prog->imports) {
    if (import.path.empty())
      continue;
    const std::string module = ast::canonical_import(import.path, importer);
    const std::string name(import.alias.empty() ? ast::last_import_segment(import.path)
                                                : import.alias);
    const auto [known, is_new] = import_aliases_[import.span.start.file].try_emplace(name, module);
    if (!is_new && known->second != module) {
      const auto first = std::ranges::find_if(prog->imports, [&](const auto& other) {
        return name == (other.alias.empty() ? ast::last_import_segment(other.path) : other.alias);
      });
      report_once(
          Code::S0001, support::format("'{}' already names the module '{}'", name, known->second),
          import.span,
          support::format("give this one another name: 'import \"{}\" as ...;'", import.path),
          {{.span = first->span, .message = support::format("the first import named '{}'", name)}});
    } else if (repl_ctx_ == nullptr &&
               !std::ranges::binary_search(prog->names, std::string_view(name)))
      report_once(Code::W0002, support::format("the module '{}' is imported but not used", module),
                  import.span, "remove the import");
  }
}

void ModuleAnalyzer::check_import_names(const ast::Program* prog, std::string_view importer) {
  if (prog == nullptr)
    return;
  for (const auto& import : prog->imports) {
    if (import.path.empty())
      continue;
    const std::string_view name =
        import.alias.empty() ? ast::last_import_segment(import.path) : import.alias;
    const std::string own = qualify_name(importer, name);
    if (!top_symbols_.contains(own))
      continue;
    // A C function has no module: another one may have declared it.
    const auto fn = fn_sigs_.find(own);
    if (fn != fn_sigs_.end() && fn->second.module_prefix != importer)
      continue;
    report_once(
        Code::S0001,
        support::format("'{}' names both an import and a declaration of this module", name),
        import.span,
        support::format("give the import another name: 'import \"{}\" as ...;'", import.path),
        {{.span = name_span_of(own), .message = support::format("the declaration of '{}'", name)}});
  }
}

std::optional<source::SourceSpan> ModuleAnalyzer::name_span_of(const std::string& name) const {
  std::optional<source::SourceSpan> span;
  const auto look_in = [&](const auto& declarations) {
    if (const auto found = declarations.find(name); found != declarations.end())
      span = found->second->name_span;
  };
  look_in(struct_decls_);
  look_in(enum_decls_);
  look_in(interface_decls_);
  look_in(alias_decls_);
  look_in(const_decls_);
  if (const auto fn = fn_sigs_.find(name); fn != fn_sigs_.end() && fn->second.ast != nullptr)
    span = fn->second.ast->name_span;
  return span;
}

void ModuleAnalyzer::pass1_index_symbols(std::span<const ast::Program* const> programs,
                                         std::span<const ImportedModule> imports) {
  for (const auto& imp : imports) {
    for (const ast::Program* prog : imp.programs) {
      index_imports(prog, imp.canonical_name);
      index_program_items(prog, imp.canonical_name);
    }
  }
  for (const ast::Program* prog : programs) {
    index_imports(prog, {});
    index_program_items(prog, {});
  }
  for (const auto& imp : imports) {
    for (const ast::Program* prog : imp.programs)
      check_import_names(prog, imp.canonical_name);
  }
  for (const ast::Program* prog : programs)
    check_import_names(prog, {});
  check_types_named_like_packages(imports);

  for (const auto& imp : imports) {
    for (const ast::Program* prog : imp.programs)
      OutsideMethods(*this).attach(prog, imp.canonical_name);
  }
  for (const ast::Program* prog : programs)
    OutsideMethods(*this).attach(prog, {});

  // Resolve concrete struct fields, enum payloads, interface methods, module constants, and
  // non-generic function signatures.
  auto prefix_of = [](std::string_view cname) -> std::string {
    const auto dot = cname.rfind('.');
    return dot == std::string_view::npos ? std::string{} : std::string(cname.substr(0, dot));
  };
  for (const auto& [name, decl] : struct_decls_) {
    if (!decl->generics.empty())
      continue;
    declare_contents(name);
  }

  for (const auto& [name, decl] : enum_decls_) {
    if (!decl->generics.empty())
      continue;
    declare_contents(name);
  }
  contents_are_declared_ = true;

  for (const auto& [name, decl] : interface_decls_) {
    cur_module_prefix_ = prefix_of(name);
    populate_interface(name, decl);
    cur_module_prefix_.clear();
  }

  for (const auto& [name, decl] : const_decls_) {
    cur_module_prefix_ = prefix_of(name);
    Constants(*this).resolve_top_const(name, decl);
    cur_module_prefix_.clear();
  }

  for (auto& [name, sig] : fn_sigs_) {
    if (sig.is_generic || sig.ast == nullptr || !sig.owner_struct.empty())
      continue;
    cur_module_prefix_ = sig.module_prefix;
    resolve_fun_signature(sig, {}, sig.owner_struct);
    cur_module_prefix_.clear();
  }
  check_repeated_externs();
}

void ModuleAnalyzer::check_types_named_like_packages(std::span<const ImportedModule> imports) {
  for (const auto& imp : imports) {
    const auto report = [&](const auto& declarations) {
      const auto found = declarations.find(imp.canonical_name);
      if (found == declarations.end())
        return;
      report_once(Code::S0001,
                  support::format("'{}' is also the name of a package", found->second->name),
                  found->second->span, "give the type another name");
    };
    report(struct_decls_);
    report(enum_decls_);
    report(interface_decls_);
  }
}

void ModuleAnalyzer::check_repeated_externs() {
  for (FnSig& again : repeated_externs_) {
    const ScopedModulePrefix scope(cur_module_prefix_, again.module_prefix);
    resolve_fun_signature(again, {}, {});
    const FnSig& first = fn_sigs_.at(again.name);
    if (again.param_types == first.param_types && again.ret_type == first.ret_type &&
        again.ast->is_variadic == first.ast->is_variadic)
      continue;
    const std::string types =
        Bounds(*this).signature_text(first.param_types, first.ret_type, first.ast->is_variadic);
    report_once(Code::S0001,
                support::format("'{}' is already declared with other types", again.name),
                again.ast->span,
                first.module_prefix.empty()
                    ? support::format("it was declared as '{}'", types)
                    : support::format("'{}' declares it as '{}'", first.module_prefix, types));
  }
}

void ModuleAnalyzer::check_duplicate(std::string_view name, source::SourceSpan span) {
  const std::string key(name);
  if (!top_symbols_.insert(key).second) {
    diag_.report(Code::S0001, support::format("duplicate top-level symbol '{}'", name), span);
  }
}

void ModuleAnalyzer::report_duplicate(std::string_view what, std::string_view name,
                                      source::SourceSpan span) {
  report_once(Code::S0001, support::format("duplicate {} '{}'", what, name), span);
}

void ModuleAnalyzer::register_struct_decl(const ast::StructDecl* decl, std::string_view prefix) {
  const std::string name = qualify_name(prefix, decl->name);
  check_duplicate(name, decl->span);
  check_unique(decl->generics, "type parameter");
  check_unique(decl->fields, "field");
  check_unique(decl->methods, "method");
  for (const ast::FunDecl* m : decl->methods) {
    check_signature_names(*m);
    check_function_marks(*m, false);
  }
  check_struct_marks(*decl);
  struct_decls_[name] = decl;
  if (decl->generics.empty()) {
    const auto sid = static_cast<std::uint32_t>(mod_.structs.size());
    mod_.structs.push_back(HirStruct{
        .id = sid,
        .name = name,
        .is_pub = decl->is_pub,
        .is_packed = decl->is_packed,
        .keeps_order = has_mark(decl->attrs, "layout"),
        .is_cell = has_mark(decl->attrs, "cell"),
        .derives_order = has_mark(decl->attrs, "derive"),
        .no_dup = has_mark(decl->attrs, "no_dup"),
        .coroutines = coroutine_use(*decl),
    });
    struct_name_to_id_[name] = sid;
    struct_name_to_type_[name] = mod_.types.intern_struct(sid, name);
  }
}

void ModuleAnalyzer::register_enum_decl(const ast::EnumDecl* decl, std::string_view prefix) {
  const std::string name = qualify_name(prefix, decl->name);
  check_duplicate(name, decl->span);
  check_unique(decl->generics, "type parameter");
  check_unique(decl->variants, "variant");
  check_unique(decl->methods, "method");
  for (const ast::FunDecl* m : decl->methods) {
    check_signature_names(*m);
    check_function_marks(*m, false);
  }
  for (const ast::Attribute& mark : decl->attrs) {
    if (mark.name == "no_dup") {
      if (!mark.arg.empty())
        diag_.report(Code::S0052, "write '@[no_dup]' with no arguments", mark.span);
    } else if (mark.name != "derive" || mark.arg != "Ord") {
      diag_.report(Code::S0052, support::format("an enum has no mark '{}'", mark.name), mark.span,
                   "write '@[derive(Ord)]' or '@[no_dup]'");
    }
  }
  enum_decls_[name] = decl;
  if (decl->generics.empty()) {
    const auto eid = static_cast<std::uint32_t>(mod_.enums.size());
    mod_.enums.push_back(HirEnum{
        .id = eid,
        .name = name,
        .is_pub = decl->is_pub,
        .derives_order = has_mark(decl->attrs, "derive"),
        .no_dup = has_mark(decl->attrs, "no_dup"),
    });
    enum_name_to_id_[name] = eid;
    enum_name_to_type_[name] = mod_.types.intern_enum(eid, name);
  }
}

void ModuleAnalyzer::register_interface_decl(const ast::InterfaceDecl* decl,
                                             std::string_view prefix) {
  const std::string name = qualify_name(prefix, decl->name);
  check_duplicate(name, decl->span);
  check_unique(decl->generics, "type parameter");
  check_unique(decl->methods, "method");
  for (const ast::FunDecl* m : decl->methods)
    check_signature_names(*m);
  interface_decls_[name] = decl;
  const auto iid = static_cast<std::uint32_t>(mod_.interfaces.size());
  mod_.interfaces.push_back(HirInterface{
      .id = iid,
      .name = name,
      .is_pub = decl->is_pub,
  });
  interface_name_to_id_[name] = iid;
  interface_name_to_type_[name] = mod_.types.intern_interface(iid, name, {}, true);
  for (const ast::TypeNode* bound : decl->bounds) {
    const auto* named = std::get_if<ast::NamedType>(&bound->kind);
    const std::optional<Bound::Kind> built_in =
        named != nullptr && named->path.size() == 1 && named->generic_args.empty()
            ? builtin_bound(named->path[0])
            : std::nullopt;
    if (built_in == Bound::Send) {
      mod_.interfaces[iid].is_sendable = true;
    } else if (built_in.has_value()) {
      diag_.report(
          Code::S0008,
          support::format("'{}' cannot be required on an interface declaration", named->path[0]),
          bound->span, "only 'Send' may appear after ':' on an interface");
    } else {
      diag_.report(Code::S0008, "an interface cannot inherit from another interface", bound->span,
                   "Tulia uses use-site 'A + B' instead of interface inheritance; only 'Send' may "
                   "appear after ':'");
    }
  }
  for (const ast::Attribute& mark : decl->attrs) {
    if (mark.name == "coroutines") {
      diag_.report(Code::S0052, "'@[coroutines(...)]' is not allowed on an interface", mark.span,
                   support::format("write 'interface {}: Send {{ ... }}' instead", decl->name));
    } else {
      diag_.report(
          Code::S0052, support::format("an interface has no mark '{}'", mark.name), mark.span,
          support::format("to require 'Send', write 'interface {}: Send {{ ... }}'", decl->name));
    }
  }
}

void ModuleAnalyzer::register_alias_decl(const ast::TypeAliasDecl* decl, std::string_view prefix) {
  const std::string name = qualify_name(prefix, decl->name);
  check_duplicate(name, decl->span);
  alias_decls_[name] = decl;
}

void ModuleAnalyzer::register_const_decl(const ast::ConstDecl* decl, std::string_view prefix) {
  const std::string name = qualify_name(prefix, decl->name);
  check_duplicate(name, decl->span);
  const_decls_[name] = decl;
}

void ModuleAnalyzer::register_fun_decl(const ast::FunDecl* decl, std::string_view prefix) {
  const std::string name =
      decl->is_extern ? std::string(decl->name) : qualify_name(prefix, decl->name);
  check_signature_names(*decl);
  const FnSig sig{
      .name = name,
      .ast = decl,
      .owner_struct = {},
      .module_prefix = std::string(prefix),
      .is_generic = !decl->generics.empty(),
  };
  if (decl->is_extern && fn_sigs_.contains(name)) {
    repeated_externs_.push_back(sig); // several modules may use the same C function
    return;
  }
  check_duplicate(name, decl->span);
  fn_sigs_[name] = sig;
}

source::SourceSpan ModuleAnalyzer::type_decl_span(const std::string& name) const {
  if (auto it = struct_decls_.find(name); it != struct_decls_.end())
    return it->second->span;
  if (auto it = enum_decls_.find(name); it != enum_decls_.end())
    return it->second->span;
  return {};
}

} // namespace tulia::sema
