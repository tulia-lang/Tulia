/// @file
/// @brief Shared canonical method-slot and subset-table helpers for multi-interface values.

#ifndef TULIA_HIR_INTERFACE_SET_HPP
#define TULIA_HIR_INTERFACE_SET_HPP

#include "tulia/hir/module.hpp"
#include "tulia/hir/types.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string_view>
#include <vector>

namespace tulia::hir {

/// @brief Maximum number of interfaces combined in a single erased value (`2^8 - 2 = 254`
///        sub-tables), preventing exponential vtable blowup on pathological inputs.
inline constexpr std::size_t kMaxCombinedInterfaces = 8;

/// @brief One method slot in the canonical flat method list of an `InterfaceType`.
struct MergedInterfaceMethod {
  std::uint32_t entry_index = 0;  ///< Index into `InterfaceType::entries`.
  std::uint32_t iface_id = 0;     ///< Index into `HirModule::interfaces`.
  std::uint32_t method_index = 0; ///< Index into `HirInterface::methods`.
  std::uint32_t slot = 0;         ///< Flat 0-based vtable slot index.
};

/// @brief Returns the canonical flat merged method list of @p iface.
///
/// Interfaces are visited in canonical sorted order (`iface.entries`), methods within each
/// interface in declaration order, deduplicating by method name (first occurrence wins). For a
/// single-interface value this matches `HirInterface::methods` in declaration order.
/// @param mod HIR module containing interface declarations.
/// @param iface Interface-value type.
/// @return Ordered merged method slots.
[[nodiscard]] inline std::vector<MergedInterfaceMethod>
merged_interface_methods(const HirModule& mod, const InterfaceType& iface) {
  std::vector<MergedInterfaceMethod> out;
  std::set<std::string_view> seen;
  const auto add_iface = [&](std::uint32_t entry_idx, std::uint32_t iid) {
    if (iid >= mod.interfaces.size())
      return;
    const auto& methods = mod.interfaces[iid].methods;
    for (std::uint32_t mi = 0; mi < methods.size(); ++mi) {
      if (seen.insert(methods[mi].name).second) {
        out.push_back(MergedInterfaceMethod{
            .entry_index = entry_idx,
            .iface_id = iid,
            .method_index = mi,
            .slot = static_cast<std::uint32_t>(out.size()),
        });
      }
    }
  };
  if (iface.entries.empty()) {
    add_iface(0, iface.iface_id);
  } else {
    for (std::uint32_t ei = 0; ei < iface.entries.size(); ++ei)
      add_iface(ei, iface.entries[ei].iface_id);
  }
  return out;
}

/// @brief Returns whether @p iface is `Send` either via `+ Send` or via any member declared `:
///        Send`.
/// @param mod HIR module containing interface declarations.
/// @param iface Interface-value type.
/// @return `true` when values of @p iface may cross coroutines.
[[nodiscard]] inline bool interface_type_is_send(const HirModule& mod, const InterfaceType& iface) {
  if (iface.is_send)
    return true;
  if (iface.entries.empty())
    return iface.iface_id < mod.interfaces.size() && mod.interfaces[iface.iface_id].is_sendable;
  return std::ranges::any_of(iface.entries, [&](const InterfaceEntry& e) {
    return e.iface_id < mod.interfaces.size() && mod.interfaces[e.iface_id].is_sendable;
  });
}

/// @brief Computes the subset bitmask of @p dst inside @p src for upcasting.
///
/// Bit `i` is set iff `src.entries[i]` appears in `dst.entries`. Returns `0` unless @p dst is a
/// strict non-empty subset of @p src (and `src.entries.size() <= kMaxCombinedInterfaces`).
/// The sub-table slot offset in `src`'s vtable is `kTableHead + merged_count + (mask - 1)`.
/// @param src Source interface set (superset).
/// @param dst Target interface set (strict subset).
/// @return Non-zero bitmask when @p dst is a strict subset of @p src, or `0` otherwise.
[[nodiscard]] inline std::uint32_t interface_subset_mask(const InterfaceType& src,
                                                         const InterfaceType& dst) {
  if (src.entries.size() <= 1 || dst.entries.empty() || dst.entries.size() >= src.entries.size() ||
      src.entries.size() > kMaxCombinedInterfaces) {
    return 0;
  }
  std::uint32_t mask = 0;
  for (const InterfaceEntry& wanted : dst.entries) {
    const auto it = std::ranges::find(src.entries, wanted);
    if (it == src.entries.end())
      return 0;
    const auto idx = static_cast<std::uint32_t>(it - src.entries.begin());
    mask |= (1U << idx);
  }
  return mask;
}

} // namespace tulia::hir

#endif // TULIA_HIR_INTERFACE_SET_HPP
