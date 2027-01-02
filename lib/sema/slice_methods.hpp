/// @file
/// @brief Methods of slices, which arrays, `Vec`, and `ByteBuf` find through their slice.

#ifndef TULIA_LIB_SEMA_SLICE_METHODS_HPP
#define TULIA_LIB_SEMA_SLICE_METHODS_HPP

#include "module_analyzer.hpp"

#include "tulia/support/spelling.hpp"

#include <memory>
#include <string_view>

namespace tulia::sema {

/// @brief Lowers calls such as `v.first()` to the functions of `std/core` that hold the methods.
class SliceMethods {
public:
  /// @param analyzer The analysis; outlives this object.
  explicit SliceMethods(ModuleAnalyzer& analyzer) : sema_(analyzer) {}

  /// @brief Lowers a method call on a slice, an array, or a type that lends its slice.
  /// @param recv The receiver or a pointer to it; consumed when there is a result.
  /// @param recv_ty Type of the receiver, without the pointer.
  /// @param fld The receiver and the name of the method, as written.
  /// @param call The call as written.
  /// @param span Span of the call.
  /// @return The call, an error expression after reporting, or null when it is no such method.
  std::unique_ptr<HirExpr> lower(std::unique_ptr<HirExpr>& recv, TypeId recv_ty,
                                 const ast::FieldExpr& fld, const ast::CallExpr& call,
                                 source::SourceSpan span);

  /// @brief Offers the names of all methods of slices.
  /// @param near Collector of similar names.
  static void offer_names(support::Closest& near);

  /// @brief Tells whether slices have a method.
  /// @param method Its name.
  /// @return `true` for the methods written in `std/core` and for `split_at`.
  static bool has(std::string_view method);

  /// @brief Tells whether a function holds one of the methods, so that no source names it.
  /// @param function Canonical name, such as `std/core.slice_first`.
  /// @return `true` for the functions that lower() calls.
  static bool is_held_by(std::string_view function);

private:
  /// @brief Takes the whole slice of a receiver, as `x[..]` does.
  /// @param recv The receiver or a pointer to it.
  /// @param changes Whether the method changes the elements.
  /// @return A slice, which is writable only if @p changes and the receiver allow it.
  std::unique_ptr<HirExpr> whole(std::unique_ptr<HirExpr> recv, bool changes);

  ModuleAnalyzer& sema_; ///< The analysis.
};

} // namespace tulia::sema

#endif // TULIA_LIB_SEMA_SLICE_METHODS_HPP
