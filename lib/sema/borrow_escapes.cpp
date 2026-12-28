/// @file
/// @brief Checks that references do not outlive what they refer to, or reach another thread.

#include "borrow_pass.hpp"

#include "tulia/diag/codes.hpp"
#include "tulia/hir/module.hpp"
#include "tulia/support/format.hpp"

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace tulia::sema {

using namespace tulia::hir;

void BorrowPass::check_escape(const Loans& loans, source::SourceSpan span, std::string_view where) {
  for (const Loan& l : loans) {
    if (!l.is_local())
      continue;
    report(Code::S0041,
           support::format("{} refers to {}, which ends with this function", where, target_name(l)),
           span,
           "return or store an owned value instead, such as "
           "'String(s as str)', a copy, or 'Owned(value)'");
    return;
  }
}

void BorrowPass::check_returned_tasks(const Loans& loans, TypeId type, source::SourceSpan span) {
  RefTypes returned;
  collect_ref_types(type, returned);
  if (returned.tasks.empty())
    return;
  for (const Loan& l : loans) {
    if (l.kind != OriginKind::Outside || l.deep || l.id >= fn_->locals.size())
      continue;
    const HirLocal& param = fn_->locals[l.id];
    const auto levels = levels_of(param.type, {});
    if (levels.size() < 2 || !hands_out_tasks(returned, levels[1].refs))
      continue;
    report(Code::S0041,
           support::format("the returned task may use what '{}' points to, but it "
                           "looks like one of the tasks that are there",
                           param.name),
           span, "give the task its own copy of what it needs, or a sync.Arc");
    return;
  }
}

void BorrowPass::check_kept(const Loan& place, const Loans& value, source::SourceSpan span) {
  for (const Loan& l : value) {
    if (l.kind != OriginKind::Outside || signature_shows(place, l))
      continue;
    const bool is_self = place.id == l.id;
    report(Code::S0041,
           support::format("{} may keep a reference into {} after the "
                           "call, which its caller cannot know",
                           target_name(place), is_self ? "itself" : target_name(l)),
           span,
           "store an owned value, or take a parameter of the type that is "
           "stored");
    return;
  }
}

std::string BorrowPass::single_coroutine_type(TypeId id, bool allow_loan_tracked_opaque) const {
  const std::span<const TypeId> send_params =
      fn_ != nullptr ? std::span<const TypeId>(fn_->send_type_params) : std::span<const TypeId>{};
  return non_send_part(mod_, id, send_params, send_cache_, allow_loan_tracked_opaque);
}

void BorrowPass::check_sendable(const Loans& loans, source::SourceSpan span,
                                std::string_view what) {
  if (loans.empty())
    return;
  report(Code::S0043, support::format("{} cannot hold a reference", what), span,
         "send an owned value; to share one, use sync.Arc![sync.Mutex![T]]");
}

} // namespace tulia::sema
