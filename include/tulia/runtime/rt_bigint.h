/// @file
/// @brief Arbitrary-precision numbers: `bigint`, `bigrat`, and `bigfloat`.

#ifndef TULIA_RUNTIME_RT_BIGINT_H
#define TULIA_RUNTIME_RT_BIGINT_H

#include "tulia/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Runtime Arbitrary-Precision `bigint` Hooks
// ============================================================================

/// @brief Creates a heap-owned TuliaBigInt from a signed 64-bit integer.
/// @param value Initial signed integer.
/// @return Newly allocated TuliaBigInt handle.
TuliaBigInt* tulia_rt_bigint_from_i64(int64_t value);

/// @brief Parses a decimal or prefixed (`0b`, `0o`, `0x`, `0z`) integer string into a TuliaBigInt.
/// @param text NUL-terminated literal text.
/// @return Newly allocated TuliaBigInt handle (panics on invalid format).
TuliaBigInt* tulia_rt_bigint_from_str(const char* text);

/// @brief Parses a decimal integer that does not end in NUL, such as `-123`.
/// @param text Digits with an optional minus sign.
/// @param len Byte length of @p text.
/// @return Newly allocated TuliaBigInt handle (panics on invalid format).
TuliaBigInt* tulia_rt_bigint_from_decimal(const char* text, int64_t len)
    TULIA_ACCESS(read_only, 1, 2);

/// @brief Writes @p value in decimal.
/// @param value Number to format.
/// @param buf Output buffer, filled only when it is large enough.
/// @param cap Capacity of @p buf in bytes.
/// @return Length of the decimal form in bytes.
int64_t tulia_rt_bigint_to_decimal(const TuliaBigInt* value, uint8_t* buf, int64_t cap)
    TULIA_ACCESS(write_only, 2, 3);

/// @brief Parses a decimal floating-point number that fills @p text, with correct rounding: JSON
///        numbers and `f64.from_str`.
/// @param text The number, with an optional sign; `inf` and `nan` too.
/// @param len Byte length of @p text.
/// @param out Receives the result; values too small to represent become zero or a subnormal number.
/// @return `1` on success, `0` when the magnitude is too large, `-1` when @p text is no number or
///         has more after it.
int32_t tulia_rt_parse_f64(const char* text, int64_t len, double* out)
    TULIA_ACCESS(read_only, 1, 2);

/// @brief Like tulia_rt_parse_f64(), for `f32.from_str`. Rounds once, from the text.
/// @param text The number, with an optional sign; `inf` and `nan` too.
/// @param len Byte length of @p text.
/// @param out Receives the result; values too small to represent become zero or a subnormal number.
/// @return As tulia_rt_parse_f64().
int32_t tulia_rt_parse_f32(const char* text, int64_t len, float* out) TULIA_ACCESS(read_only, 1, 2);

/// @brief Writes the shortest decimal form that reads back as @p value, always with a fraction or
///        an exponent.
/// @param value Finite number.
/// @param buf Output buffer of at least 32 bytes.
/// @return Number of bytes written.
int64_t tulia_rt_format_f64(double value, uint8_t* buf);

/// @brief Finds how much of @p len bytes at @p ptr is well-formed UTF-8.
/// @param ptr Bytes to check.
/// @param len Byte count.
/// @return Number of bytes before the first that does not belong to a character; @p len when all
///         do.
int64_t tulia_rt_utf8_prefix(const uint8_t* ptr, int64_t len) TULIA_ACCESS(read_only, 1, 2);

/// @brief Stops the program because a text is cut inside a character (`RT0020`).
/// @param ptr The whole text.
/// @param len Its byte count.
/// @param at Where it is cut; not at the start or end of a character.
/// @param place Where in the source, or an empty string.
void tulia_rt_text_cut(const uint8_t* ptr, int64_t len, int64_t at, const char* place);

/// @brief Clones an existing TuliaBigInt handle.
/// @param src Source handle.
/// @return Newly allocated copy.
TuliaBigInt* tulia_rt_bigint_clone(const TuliaBigInt* src);

/// @brief Destroys and frees a TuliaBigInt handle (`NULL`-safe).
/// @param val Handle to drop.
void tulia_rt_bigint_drop(TuliaBigInt* val);

/// @brief Computes `a + b` returning a new TuliaBigInt handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Sum handle.
TuliaBigInt* tulia_rt_bigint_add(const TuliaBigInt* a, const TuliaBigInt* b);

/// @brief Computes `a - b` returning a new TuliaBigInt handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Difference handle.
TuliaBigInt* tulia_rt_bigint_sub(const TuliaBigInt* a, const TuliaBigInt* b);

/// @brief Computes `a * b` returning a new TuliaBigInt handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Product handle.
TuliaBigInt* tulia_rt_bigint_mul(const TuliaBigInt* a, const TuliaBigInt* b);

/// @brief Computes truncated `a / b` (traps on division by zero).
/// @param a Dividend.
/// @param b Non-zero divisor.
/// @return Quotient handle.
TuliaBigInt* tulia_rt_bigint_div(const TuliaBigInt* a, const TuliaBigInt* b);

/// @brief Computes truncated `a % b` (traps on division by zero).
/// @param a Dividend.
/// @param b Non-zero divisor.
/// @return Remainder handle.
TuliaBigInt* tulia_rt_bigint_mod(const TuliaBigInt* a, const TuliaBigInt* b);

/// @brief Computes `base ** exp`.
/// @param base Any value.
/// @param exp Exponent. A negative one, or one that gives more than 2^30 bits,
///            stops the program (`RT0005`).
/// @return New value.
TuliaBigInt* tulia_rt_bigint_pow(const TuliaBigInt* base, const TuliaBigInt* exp);

/// @brief Computes `a & b` on the two's-complement values.
/// @param a Left operand.
/// @param b Right operand.
/// @return Result handle.
TuliaBigInt* tulia_rt_bigint_and(const TuliaBigInt* a, const TuliaBigInt* b);

/// @brief Computes `a | b` on the two's-complement values.
/// @param a Left operand.
/// @param b Right operand.
/// @return Result handle.
TuliaBigInt* tulia_rt_bigint_or(const TuliaBigInt* a, const TuliaBigInt* b);

/// @brief Computes `a ^ b` on the two's-complement values.
/// @param a Left operand.
/// @param b Right operand.
/// @return Result handle.
TuliaBigInt* tulia_rt_bigint_xor(const TuliaBigInt* a, const TuliaBigInt* b);

/// @brief Computes `a << amount`; panics with `RT0005` when @p amount is negative or too large to
///        hold.
/// @param a Operand.
/// @param amount Number of bits.
/// @return Result handle.
TuliaBigInt* tulia_rt_bigint_shl(const TuliaBigInt* a, const TuliaBigInt* amount);

/// @brief Computes `a >> amount`, rounding down; panics with `RT0005` when @p amount is negative.
/// @param a Operand.
/// @param amount Number of bits.
/// @return Result handle.
TuliaBigInt* tulia_rt_bigint_shr(const TuliaBigInt* a, const TuliaBigInt* amount);

/// @brief Computes `~a`.
/// @param a Operand.
/// @return Result handle.
TuliaBigInt* tulia_rt_bigint_not(const TuliaBigInt* a);

/// @brief Computes unary `-a`.
/// @param a Operand.
/// @return Negated handle.
TuliaBigInt* tulia_rt_bigint_neg(const TuliaBigInt* a);

/// @brief Three-way compares `a` and `b`.
/// @param a Left operand.
/// @param b Right operand.
/// @return `-1` if `a < b`, `0` if `a == b`, `+1` if `a > b`.
int32_t tulia_rt_bigint_cmp(const TuliaBigInt* a, const TuliaBigInt* b);

/// @brief Converts a TuliaBigInt to signed 64-bit integer (truncating if out of range).
/// @param a Operand.
/// @return Signed 64-bit value.
int64_t tulia_rt_bigint_to_i64(const TuliaBigInt* a);

/// @brief Creates a TuliaBigInt from a fixed-width integer of any size.
/// @param words Two's complement value, lowest word first, sign- or zero-extended to whole words.
/// @param count Number of words.
/// @param is_signed `1` when the highest bit is a sign.
/// @return Newly allocated TuliaBigInt handle.
TuliaBigInt* tulia_rt_bigint_from_words(const uint64_t* words, int64_t count, int32_t is_signed);

/// @brief Writes @p a as a fixed-width integer, dropping bits that do not fit.
/// @param a Operand.
/// @param words Receives the two's complement value, lowest word first.
/// @param count Number of words.
void tulia_rt_bigint_to_words(const TuliaBigInt* a, uint64_t* words, int64_t count);

/// @brief Creates a TuliaBigInt from a float, dropping the fraction.
/// @param value Number (panics with `RT0006` on NaN and infinity).
/// @return Newly allocated TuliaBigInt handle.
TuliaBigInt* tulia_rt_bigint_from_f64(double value);

/// @brief Converts a TuliaBigInt to the closest `f64`.
/// @param a Operand.
/// @return Converted value, infinite when out of range.
double tulia_rt_bigint_to_f64(const TuliaBigInt* a);

/// @brief Converts a TuliaBigInt to the closest `f32`, rounding once.
/// @param a Operand.
/// @return Converted value, infinite when out of range.
float tulia_rt_bigint_to_f32(const TuliaBigInt* a);

// ============================================================================
// Runtime Arbitrary-Precision `bigrat` & `bigfloat` Hooks
// ============================================================================

/// @brief Creates a reduced TuliaBigRat `num / den`.
/// @param num Signed 64-bit numerator.
/// @param den Non-zero signed 64-bit denominator.
/// @return Newly allocated TuliaBigRat handle.
TuliaBigRat* tulia_rt_bigrat_from_i64(int64_t num, int64_t den);

/// @brief Creates the whole number @p value as a TuliaBigRat.
/// @param value Non-null TuliaBigInt handle.
/// @return Newly allocated TuliaBigRat handle.
TuliaBigRat* tulia_rt_bigrat_from_bigint(const TuliaBigInt* value);

/// @brief The numerator of @p a in lowest terms; its sign is the number's.
/// @param a The rational.
/// @return A new integer.
TuliaBigInt* tulia_rt_bigrat_num(const TuliaBigRat* a);

/// @brief The denominator of @p a in lowest terms, always positive.
/// @param a The rational.
/// @return A new integer.
TuliaBigInt* tulia_rt_bigrat_den(const TuliaBigRat* a);

/// @brief Bits needed to write the magnitude of @p a; 0 for zero.
/// @param a The integer.
/// @return The count.
uint64_t tulia_rt_bigint_bit_len(const TuliaBigInt* a);

/// @brief Converts a TuliaBigRat to the closest `f64`.
/// @param a Operand.
/// @return Converted value.
double tulia_rt_bigrat_to_f64(const TuliaBigRat* a);

/// @brief Converts a TuliaBigRat to the closest `f32`, rounding once.
/// @param a Operand.
/// @return Converted value, infinite when out of range.
float tulia_rt_bigrat_to_f32(const TuliaBigRat* a);

/// @brief Converts a TuliaBigFloat to the closest `f64`.
/// @param a Operand.
/// @return Converted value.
double tulia_rt_bigfloat_to_f64(const TuliaBigFloat* a);

/// @brief Converts a TuliaBigFloat to the closest `f32`, rounding once.
/// @param a Operand.
/// @return Converted value, infinite when out of range.
float tulia_rt_bigfloat_to_f32(const TuliaBigFloat* a);

/// @brief Clones an existing TuliaBigRat handle.
/// @param src Source handle (`NULL` clones as zero).
/// @return Newly allocated copy.
TuliaBigRat* tulia_rt_bigrat_clone(const TuliaBigRat* src);

/// @brief Destroys and frees a TuliaBigRat handle (`NULL`-safe).
/// @param val Handle to drop.
void tulia_rt_bigrat_drop(TuliaBigRat* val);

/// @brief Computes `a + b` returning a new TuliaBigRat handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Sum handle.
TuliaBigRat* tulia_rt_bigrat_add(const TuliaBigRat* a, const TuliaBigRat* b);

/// @brief Computes `a - b` returning a new TuliaBigRat handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Difference handle.
TuliaBigRat* tulia_rt_bigrat_sub(const TuliaBigRat* a, const TuliaBigRat* b);

/// @brief Computes `a * b` returning a new TuliaBigRat handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Product handle.
TuliaBigRat* tulia_rt_bigrat_mul(const TuliaBigRat* a, const TuliaBigRat* b);

/// @brief Computes `a / b` returning a new TuliaBigRat handle (traps on zero divisor).
/// @param a Dividend.
/// @param b Non-zero divisor.
/// @return Quotient handle.
TuliaBigRat* tulia_rt_bigrat_div(const TuliaBigRat* a, const TuliaBigRat* b);

/// @brief Computes what is left of `a / b` when the quotient is cut to a whole number.
/// @param a Dividend, which gives the result its sign.
/// @param b Non-zero divisor.
/// @return Handle of the exact remainder.
TuliaBigRat* tulia_rt_bigrat_mod(const TuliaBigRat* a, const TuliaBigRat* b);

/// @brief Computes unary `-a` for TuliaBigRat.
/// @param a Operand.
/// @return Negated handle.
TuliaBigRat* tulia_rt_bigrat_neg(const TuliaBigRat* a);

/// @brief Three-way compares two TuliaBigRat handles (`-1`, `0`, `+1`).
/// @param a Left operand.
/// @param b Right operand.
/// @return Comparison sign.
int32_t tulia_rt_bigrat_cmp(const TuliaBigRat* a, const TuliaBigRat* b);

/// @brief Creates a TuliaBigFloat from a signed 64-bit integer.
/// @param value Integer value.
/// @param digits Decimal digits of the precision (`<= 0` uses the default).
/// @return Newly allocated TuliaBigFloat handle.
TuliaBigFloat* tulia_rt_bigfloat_from_i64(int64_t value, int64_t digits);

/// @brief Creates a TuliaBigFloat from an IEEE-754 double.
/// @param value Double value.
/// @param digits Decimal digits of the precision (`<= 0` uses the default).
/// @return Newly allocated TuliaBigFloat handle.
TuliaBigFloat* tulia_rt_bigfloat_from_f64(double value, int64_t digits);

/// @brief Creates a TuliaBigFloat from a TuliaBigInt.
/// @param value Non-null TuliaBigInt handle.
/// @param digits Decimal digits of the precision (`<= 0` uses the default).
/// @return Newly allocated TuliaBigFloat handle.
TuliaBigFloat* tulia_rt_bigfloat_from_bigint(const TuliaBigInt* value, int64_t digits);

/// @brief Clones an existing TuliaBigFloat handle.
/// @param src Source handle (`NULL` clones as zero).
/// @return Newly allocated copy.
TuliaBigFloat* tulia_rt_bigfloat_clone(const TuliaBigFloat* src);

/// @brief Destroys and frees a TuliaBigFloat handle (`NULL`-safe).
/// @param val Handle to drop.
void tulia_rt_bigfloat_drop(TuliaBigFloat* val);

/// @brief Computes `a + b` returning a new TuliaBigFloat handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Sum handle.
TuliaBigFloat* tulia_rt_bigfloat_add(const TuliaBigFloat* a, const TuliaBigFloat* b);

/// @brief Computes `a - b` returning a new TuliaBigFloat handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Difference handle.
TuliaBigFloat* tulia_rt_bigfloat_sub(const TuliaBigFloat* a, const TuliaBigFloat* b);

/// @brief Computes `a * b` returning a new TuliaBigFloat handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Product handle.
TuliaBigFloat* tulia_rt_bigfloat_mul(const TuliaBigFloat* a, const TuliaBigFloat* b);

/// @brief Computes `a / b` returning a new TuliaBigFloat handle.
/// @param a Dividend.
/// @param b Non-zero divisor.
/// @return Quotient handle.
TuliaBigFloat* tulia_rt_bigfloat_div(const TuliaBigFloat* a, const TuliaBigFloat* b);

/// @brief Computes what is left of `a / b` when the quotient is cut to a whole number.
/// @param a Dividend, which gives the result its sign.
/// @param b Non-zero divisor.
/// @return Handle of the exact remainder.
TuliaBigFloat* tulia_rt_bigfloat_mod(const TuliaBigFloat* a, const TuliaBigFloat* b);

/// @brief Computes unary `-a` for TuliaBigFloat.
/// @param a Operand.
/// @return Negated handle.
TuliaBigFloat* tulia_rt_bigfloat_neg(const TuliaBigFloat* a);

/// @brief Computes `sqrt(a)` for TuliaBigFloat (traps if negative).
/// @param a Non-negative operand.
/// @return Square root handle.
TuliaBigFloat* tulia_rt_bigfloat_sqrt(const TuliaBigFloat* a);

/// @brief Computes `e` raised to a TuliaBigFloat (traps if the result is out of range).
/// @param a Exponent.
/// @return Result handle.
TuliaBigFloat* tulia_rt_bigfloat_exp(const TuliaBigFloat* a);

/// @brief Computes the natural logarithm of a TuliaBigFloat (traps if not positive).
/// @param a Positive operand.
/// @return Result handle.
TuliaBigFloat* tulia_rt_bigfloat_ln(const TuliaBigFloat* a);

/// @brief Computes the logarithm to base 2 of a TuliaBigFloat (traps if not positive).
/// @param a Positive operand.
/// @return Result handle.
TuliaBigFloat* tulia_rt_bigfloat_log2(const TuliaBigFloat* a);

/// @brief Computes the logarithm to base 10 of a TuliaBigFloat (traps if not positive).
/// @param a Positive operand.
/// @return Result handle.
TuliaBigFloat* tulia_rt_bigfloat_log10(const TuliaBigFloat* a);

/// @brief Computes the logarithm of a TuliaBigFloat to any base (traps if there is none).
/// @param a Positive operand.
/// @param base Positive base other than 1.
/// @return Result handle.
TuliaBigFloat* tulia_rt_bigfloat_log(const TuliaBigFloat* a, const TuliaBigFloat* base);

/// @brief Three-way compares two TuliaBigFloat handles (`-1`, `0`, `+1`).
/// @param a Left operand.
/// @param b Right operand.
/// @return Comparison sign.
int32_t tulia_rt_bigfloat_cmp(const TuliaBigFloat* a, const TuliaBigFloat* b);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // TULIA_RUNTIME_RT_BIGINT_H
