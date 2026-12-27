/// @file
/// @brief Which numbers an integer of a given width holds.
#ifndef TULIA_LIB_SEMA_INTEGER_RANGES_HPP
#define TULIA_LIB_SEMA_INTEGER_RANGES_HPP

#include "tulia/bigint/bigint.hpp"

#include <cstdint>

namespace tulia::sema {

/// @brief Tests whether @p value fits inside a signed `bits`-bit two's-complement integer.
/// @param value Exact BigInt literal value.
/// @param bits Bit width (`1..65535`).
/// @return `true` if `-2^(bits-1) <= value <= 2^(bits-1) - 1`.
[[nodiscard]] bool fits_signed_bits(const BigInt& value, std::uint32_t bits);

/// @brief Tests whether @p value fits inside an unsigned `bits`-bit integer.
/// @param value Exact BigInt literal value.
/// @param bits Bit width (`1..65535`).
/// @return `true` if `0 <= value <= 2^bits - 1`.
[[nodiscard]] bool fits_unsigned_bits(const BigInt& value, std::uint32_t bits);

} // namespace tulia::sema

#endif // TULIA_LIB_SEMA_INTEGER_RANGES_HPP
