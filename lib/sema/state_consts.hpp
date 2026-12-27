/// @file
/// @brief Compile-time constant and type-alias evaluation state.

#ifndef TULIA_LIB_SEMA_STATE_CONSTS_HPP
#define TULIA_LIB_SEMA_STATE_CONSTS_HPP

#include "tulia/hir/fwd.hpp"
#include "tulia/hir/types.hpp"

#include <map>
#include <set>
#include <string>
#include <utility>

namespace tulia::sema {

using namespace tulia::hir;

/// @brief Evaluated constants and recursion guards for constants and type aliases.
struct ConstState {
  /// Type and value of each constant evaluated so far.
  std::map<std::string, std::pair<TypeId, ConstValue>> resolved_consts_;
  /// Constants being evaluated, to find one that needs itself.
  std::set<std::string> resolving_consts_;
  /// The constant being evaluated uses one that has an error of its own.
  bool const_failed_ = false;
  /// Aliases being resolved, to find one that names itself.
  std::set<std::string> resolving_aliases_;
};

} // namespace tulia::sema

#endif // TULIA_LIB_SEMA_STATE_CONSTS_HPP
