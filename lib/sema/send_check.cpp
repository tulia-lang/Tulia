/// @file
/// @brief Implementation of the unified memoized `Send` check.

#include "send_check.hpp"

#include "tulia/hir/items.hpp"
#include "tulia/hir/module.hpp"
#include "tulia/hir/types.hpp"

#include <algorithm>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace tulia::sema {

using namespace tulia::hir;

namespace {

/// @brief Recursive worker for `non_send_part()` with cycle and type-param tracking.
/// @param mod HIR module owning the type table and nominal declarations.
/// @param id Type to inspect.
/// @param behind_ref `true` when inspecting behind `*T`, `*mut T`, `[]T`, or `[]mut T`.
/// @param send_type_params Type parameters known to satisfy `Send`.
/// @param cache Memoization cache.
/// @param allow_loan_tracked_opaque Whether plain `FunctionType` / `AnyType` are deferred to loans.
/// @param visiting Active `(TypeId, behind_ref)` stack for cycle detection.
/// @param hit_cycle Set to `true` if a recursive back-edge was encountered.
/// @param hit_param Set to `true` if a `TypeParamType` was encountered.
/// @return Name of the first non-`Send` part, or empty string if `Send`.
std::string check_send_impl(const HirModule& mod, TypeId id, bool behind_ref,
                            std::span<const TypeId> send_type_params, SendCheckCache& cache,
                            bool allow_loan_tracked_opaque,
                            std::set<std::pair<TypeId, bool>>& visiting, bool& hit_cycle,
                            bool& hit_param) {
  if (id == kInvalidTypeId)
    return {};

  auto& memo = allow_loan_tracked_opaque ? cache.loan_tracked_memo : cache.strict_memo;
  const std::pair<TypeId, bool> key{id, behind_ref};
  if (const auto it = memo.find(key); it != memo.end())
    return it->second;

  if (!visiting.insert(key).second) {
    hit_cycle = true;
    return {};
  }

  bool local_cycle = false;
  bool local_param = false;
  const auto recurse = [&](TypeId child, bool child_behind_ref, bool child_allow_opaque) {
    return check_send_impl(mod, child, child_behind_ref, send_type_params, cache,
                           child_allow_opaque, visiting, local_cycle, local_param);
  };
  const auto first_of = [&](const std::vector<TypeId>& ids, bool child_behind_ref,
                            bool child_allow_opaque) {
    for (const TypeId t : ids) {
      if (auto n = recurse(t, child_behind_ref, child_allow_opaque); !n.empty())
        return n;
    }
    return std::string{};
  };

  std::string result = std::visit(
      [&](const auto& k) -> std::string {
        using T = std::decay_t<decltype(k)>;
        if constexpr (std::is_same_v<T, RawPtrType>) {
          return "RawPtr";
        } else if constexpr (std::is_same_v<T, RegionType>) {
          // Owned `Region` is `Send`; a borrowed `Region` (`*Region`, `[]Region`) is not.
          return behind_ref ? "Region" : std::string{};
        } else if constexpr (std::is_same_v<T, FunctionType>) {
          if (k.is_sendable || allow_loan_tracked_opaque)
            return {};
          return mod.types.to_string(id);
        } else if constexpr (std::is_same_v<T, AnyType>) {
          if (k.is_send || allow_loan_tracked_opaque)
            return {};
          return "Any";
        } else if constexpr (std::is_same_v<T, TypeParamType>) {
          local_param = true;
          if (std::ranges::contains(send_type_params, id))
            return {};
          return k.name;
        } else if constexpr (std::is_same_v<T, InterfaceType>) {
          if (k.is_send)
            return {};
          if (!k.entries.empty()) {
            const bool any_send = std::ranges::any_of(k.entries, [&](const InterfaceEntry& e) {
              return e.iface_id < mod.interfaces.size() && mod.interfaces[e.iface_id].is_sendable;
            });
            return any_send ? std::string{} : mod.types.to_string(id);
          }
          return k.iface_id < mod.interfaces.size() && mod.interfaces[k.iface_id].is_sendable
                     ? std::string{}
                     : mod.types.to_string(id);
        } else if constexpr (std::is_same_v<T, StructType>) {
          const auto& hs = mod.structs[k.struct_id];
          const bool has_raw =
              std::ranges::contains(hs.fields, mod.types.raw_ptr_ty(), &HirStructField::type);
          if (hs.coroutines == CoroutineUse::One ||
              (has_raw && hs.coroutines == CoroutineUse::ByFields))
            return mod.types.to_string(id);
          std::vector<TypeId> parts = hs.type_args;
          for (const auto& f : hs.fields) {
            // `@[coroutines(any)]` is the unsafe trust directive for direct `RawPtr` fields.
            if (hs.coroutines == CoroutineUse::Any && f.type == mod.types.raw_ptr_ty())
              continue;
            parts.push_back(f.type);
          }
          return first_of(parts, behind_ref, allow_loan_tracked_opaque);
        } else if constexpr (std::is_same_v<T, EnumType>) {
          const auto& he = mod.enums[k.enum_id];
          std::vector<TypeId> parts = he.type_args;
          for (const auto& v : he.variants)
            parts.insert(parts.end(), v.payload.begin(), v.payload.end());
          return first_of(parts, behind_ref, allow_loan_tracked_opaque);
        } else if constexpr (std::is_same_v<T, PointerType>) {
          if (k.pointee == mod.types.region_ty())
            return mod.types.to_string(id);
          return recurse(k.pointee, true, allow_loan_tracked_opaque);
        } else if constexpr (std::is_same_v<T, SliceType>) {
          if (k.elem == mod.types.region_ty())
            return mod.types.to_string(id);
          return recurse(k.elem, true, allow_loan_tracked_opaque);
        } else if constexpr (std::is_same_v<T, ArrayType>) {
          return recurse(k.elem, behind_ref, allow_loan_tracked_opaque);
        } else if constexpr (std::is_same_v<T, TupleType>) {
          return first_of(k.elems, behind_ref, allow_loan_tracked_opaque);
        } else if constexpr (std::is_same_v<T, UnionType>) {
          return first_of(k.members, behind_ref, allow_loan_tracked_opaque);
        } else if constexpr (std::is_same_v<T, ChanType>) {
          // A channel handle crosses tasks only if its element type is strictly `Send`.
          return recurse(k.elem, false, false);
        } else if constexpr (std::is_same_v<T, TaskType>) {
          // A task handle crosses tasks only if its result type is strictly `Send`.
          return recurse(k.result, false, false);
        } else {
          return {};
        }
      },
      mod.types.get(id).kind);

  visiting.erase(key);
  hit_cycle |= local_cycle;
  hit_param |= local_param;

  // Cache when independent of type parameters and either acyclic or proven non-Send.
  if (!local_param && (!local_cycle || !result.empty()))
    memo.emplace(key, result);

  return result;
}

} // namespace

std::string non_send_part(const hir::HirModule& mod, hir::TypeId type,
                          std::span<const hir::TypeId> send_type_params, SendCheckCache& cache,
                          bool allow_loan_tracked_opaque) {
  std::set<std::pair<TypeId, bool>> visiting;
  bool hit_cycle = false;
  bool hit_param = false;
  return check_send_impl(mod, type, false, send_type_params, cache, allow_loan_tracked_opaque,
                         visiting, hit_cycle, hit_param);
}

} // namespace tulia::sema
