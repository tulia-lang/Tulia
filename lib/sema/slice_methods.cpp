/// @file
/// @brief Implementation of SliceMethods.

#include "slice_methods.hpp"

#include "arguments.hpp"
#include "builtins.hpp"
#include "calls.hpp"
#include "generics.hpp"
#include "operator_methods.hpp"
#include "place.hpp"

#include "tulia/ast/expressions.hpp"
#include "tulia/diag/codes.hpp"
#include "tulia/hir/expressions.hpp"
#include "tulia/support/format.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace tulia::sema {

using namespace tulia::hir;
using diag::Code;

namespace {

/// @brief What starts the name of each function that holds a method.
constexpr std::string_view kPrefix = "std/core.slice_";

/// @brief One method, held by the function `slice_<name>` of `std/core`.
struct SliceMethod {
  std::string_view name; ///< Name of the method.
  bool changes = false;  ///< Whether it takes a `[]mut T`.
};

constexpr std::array<SliceMethod, 19> kSliceMethods{{
    {.name = "is_empty"},
    {.name = "get"},
    {.name = "get_or"},
    {.name = "first"},
    {.name = "last"},
    {.name = "contains"},
    {.name = "starts_with"},
    {.name = "ends_with"},
    {.name = "get_mut", .changes = true},
    {.name = "first_mut", .changes = true},
    {.name = "last_mut", .changes = true},
    {.name = "swap", .changes = true},
    {.name = "reverse", .changes = true},
    {.name = "sort", .changes = true},
    {.name = "sort_by", .changes = true},
    {.name = "sort_by_key", .changes = true},
    {.name = "sort_unstable", .changes = true},
    {.name = "sort_unstable_by", .changes = true},
    {.name = "sort_unstable_by_key", .changes = true},
}};

} // namespace

std::unique_ptr<HirExpr> SliceMethods::whole(std::unique_ptr<HirExpr> recv, bool changes) {
  auto& types = sema_.mod_.types;
  OperatorMethods operators(sema_);
  if (std::holds_alternative<PointerType>(types.get(recv->type).kind))
    recv = sema_.deref(std::move(recv));
  if (changes)
    operators.make_writable(*recv);
  const auto span = recv->span;
  if (const auto* array = std::get_if<ArrayType>(&types.get(recv->type).kind)) {
    const TypeId elem = array->elem;
    const bool is_writable =
        changes && find_read_only(types, *sema_.cur_fn_, recv.get()).writable();
    return std::make_unique<HirExpr>(
        HirExpr{.type = types.intern_slice(elem, is_writable),
                .span = span,
                .kind = HirSlice{.target = std::move(recv), .start = nullptr, .end = nullptr}});
  }
  if (const auto* slice = std::get_if<SliceType>(&types.get(recv->type).kind)) {
    // Reached through a `*T`, a `[]mut` only allows reading.
    if (!changes || !slice->is_mut ||
        find_read_only(types, *sema_.cur_fn_, recv.get(), true).writable())
      return recv;
    return std::make_unique<HirExpr>(
        HirExpr{.type = types.intern_slice(slice->elem, false),
                .span = span,
                .kind = HirSlice{.target = std::move(recv), .start = nullptr, .end = nullptr}});
  }
  if (!changes)
    return operators.borrowed(std::move(recv));
  return operators.lower_slice(recv, ast::SliceExpr{}, span);
}

std::unique_ptr<HirExpr> SliceMethods::lower(std::unique_ptr<HirExpr>& recv, TypeId recv_ty,
                                             const ast::FieldExpr& fld, const ast::CallExpr& call,
                                             source::SourceSpan span) {
  auto& types = sema_.mod_.types;
  const auto& kind = types.get(recv_ty).kind;
  const bool is_array = std::holds_alternative<ArrayType>(kind);
  if (!is_array && !std::holds_alternative<SliceType>(kind) &&
      !OperatorMethods(sema_).lends_slice(recv_ty))
    return nullptr;
  if (fld.field == "split_at" && !std::holds_alternative<SliceType>(kind))
    return Builtins(sema_).lower_split(whole(std::move(recv), is_array), call, span);
  const auto* const method = std::ranges::find(kSliceMethods, fld.field, &SliceMethod::name);
  if (method == kSliceMethods.end())
    return nullptr;
  std::string target = support::format("{}{}", kPrefix, method->name);
  const auto sig = sema_.fn_sigs_.find(target);
  if (sig == sema_.fn_sigs_.end() || sig->second.ast == nullptr)
    return sema_.error_expr(span);

  CallSite site{.args = call.args, .options = call.options, .span = span, .is_chosen = true};
  const auto& decl = *sig->second.ast;
  if (!bind_arguments(site, decl.params.subspan(1), false, method->name, sema_.derived_code_,
                      sema_.diag_, decl.is_variadic))
    return sema_.error_expr(span);
  // From here on the slice is the first argument, from which the type of the elements follows.
  std::vector<const ast::Expr*> args{fld.target};
  args.insert(args.end(), site.args.begin(), site.args.end());
  site.args = sema_.derived_code_.alloc_span(args);
  for (auto& place : site.order)
    ++place;
  site.order.insert(site.order.begin(), 0);

  auto slice = whole(std::move(recv), method->changes);
  const auto* elements = std::get_if<SliceType>(&types.get(slice->type).kind);
  if (elements == nullptr)
    return sema_.error_expr(span);
  if (const auto* given = std::get_if<SliceType>(&types.get(recv_ty).kind);
      given != nullptr && method->changes && !elements->is_mut) {
    sema_.diag_.report(
        Code::S0005,
        support::format("cannot change a value through a '{}'", types.to_string(slice->type)), span,
        given->is_mut ? "take a '*mut' pointer to what holds the slice" : "take a '[]mut' slice");
    return sema_.error_expr(span);
  }
  const TypeId elem = elements->elem;
  site.lowered.resize(site.args.size());
  site.lowered[0] = std::move(slice);
  if (decl.generics.size() == 1) {
    target = Generics(sema_).instantiate_generic_fun(target, {elem}, span);
    if (target.empty())
      return sema_.error_expr(span);
  }
  return Calls(sema_).build_direct_call(std::move(target), nullptr, std::move(site));
}

void SliceMethods::offer_names(support::Closest& near) {
  near.offer("split_at");
  for (const SliceMethod& method : kSliceMethods)
    near.offer(method.name);
}

bool SliceMethods::has(std::string_view method) {
  return method == "split_at" || std::ranges::contains(kSliceMethods, method, &SliceMethod::name);
}

bool SliceMethods::is_held_by(std::string_view function) {
  return function.starts_with(kPrefix) &&
         std::ranges::contains(kSliceMethods, function.substr(kPrefix.size()), &SliceMethod::name);
}

} // namespace tulia::sema
