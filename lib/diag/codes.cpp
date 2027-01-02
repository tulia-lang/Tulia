/// @file
/// @brief Table of every diagnostic and trap code.

#include "tulia/diag/codes.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace tulia::diag {

namespace {

/// Indexed by the value of the code.
constexpr std::array kCodes{
// Doxygen cannot read the list; docs/errors/ describes each code.
/// @cond
#define TULIA_CODE(code, kind, title) CodeInfo{Code::code, #code, CodeKind::kind, title},
#include "tulia/diag/codes.def"
#undef TULIA_CODE
    /// @endcond
};
static_assert(kCodes.size() <= 256, "Code needs a wider underlying type");

constexpr std::array kRetired{
// Doxygen cannot read the list; docs/errors/ describes each code.
/// @cond
#define TULIA_CODE(code, kind, title)
#define TULIA_RETIRED_CODE(code, version, title) RetiredCode{#code, version, title},
#include "tulia/diag/codes.def"
#undef TULIA_CODE
    /// @endcond
};
static_assert(std::ranges::none_of(kRetired,
                                   [](const RetiredCode& retired) {
                                     return std::ranges::contains(kCodes, retired.name,
                                                                  &CodeInfo::name);
                                   }),
              "the number of a removed code cannot be used again");

} // namespace

std::span<const CodeInfo> all_codes() noexcept {
  return kCodes;
}

std::span<const RetiredCode> retired_codes() noexcept {
  return kRetired;
}

const CodeInfo& info(Code code) noexcept {
  return kCodes[static_cast<std::size_t>(code)];
}

std::string_view to_string(Code code) noexcept {
  return info(code).name;
}

bool is_unused_code(Code code) noexcept {
  return code == Code::W0001 || code == Code::W0002 || code == Code::W0006 || code == Code::W0007 ||
         code == Code::W0008;
}

std::optional<Code> find_code(std::string_view name) noexcept {
  const auto it = std::ranges::find(kCodes, name, &CodeInfo::name);
  if (it == kCodes.end())
    return std::nullopt;
  return it->code;
}

} // namespace tulia::diag
