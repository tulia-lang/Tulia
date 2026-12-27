/// @file
/// @brief Runtime `extern "C"` bridge wrapping tulia::BigInt for compiled code.

#include "tulia/runtime/rt_bigint.h"

#include "rt_format.hpp"

#include "tulia/bigint/bigfloat.hpp"
#include "tulia/bigint/bigint.hpp"
#include "tulia/bigint/bigrat.hpp"
#include "tulia/runtime/rt_panic.h"
#include "tulia/runtime/rt_string.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <numbers>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

/// @brief What a `bigint` of a program points to.
struct TuliaBigInt {
  tulia::BigInt value; ///< The number.
};

/// @brief What a `bigrat` of a program points to.
struct TuliaBigRat {
  tulia::bigint::BigRat value; ///< The number.
};

/// @brief What a `bigfloat` of a program points to.
struct TuliaBigFloat {
  tulia::bigint::BigFloat value; ///< The number.
};

namespace {

/// @brief Appends a decimal number.
/// @param out Receives the text.
/// @param text The number, with a minus sign when it is below zero.
/// @param spec How to show it, or null.
void append_decimal(TuliaString& out, std::string_view text, const TuliaFmtSpec* spec) {
  const bool is_negative = text.starts_with('-');
  if (is_negative)
    text.remove_prefix(1);
  tulia::runtime::append_number(out, is_negative, text, 10, spec);
}

/// @brief Returns the bits that a number needs to be exact to some decimal digits.
/// @param digits Decimal digits; the default precision below 1.
std::size_t bits_for(std::int64_t digits) {
  if (digits <= 0)
    return tulia::bigint::BigFloat::kDefaultPrecision;
  constexpr double kBitsPerDigit = std::numbers::ln10 / std::numbers::ln2;
  // More would not fit in memory, and the product must fit in the result.
  constexpr std::int64_t kMostDigits = std::int64_t{1} << 40;
  const auto exact = static_cast<double>(std::min(digits, kMostDigits)) * kBitsPerDigit;
  return static_cast<std::size_t>(std::ceil(exact)) + 1;
}

/// @brief Gives a program a number, unless its exponent is out of range.
/// @param value The number.
/// @return A handle that the program owns; 0 for a number that is too close to 0.
TuliaBigFloat* handle_of(tulia::bigint::BigFloat value) {
  // As in Go's math/big. Without a limit, exponents would wrap around at some point.
  constexpr std::int64_t kLargestMagnitude = std::int64_t{1} << 31;
  if (value.magnitude() > kLargestMagnitude)
    tulia_rt_panic("RT0006", "bigfloat out of range: it is above 2 ** (2 ** 31)");
  if (value.magnitude() < -kLargestMagnitude)
    value = tulia::bigint::BigFloat(value.precision());
  return new TuliaBigFloat{.value = std::move(value)};
}

/// @brief Gives a program the result of a function, or stops it when there is none.
/// @param result The result.
/// @param problem What to say when there is none.
/// @return A handle that the program owns.
TuliaBigFloat* handle_of(std::expected<tulia::bigint::BigFloat, tulia::bigint::BigIntError> result,
                         const char* problem) {
  if (!result) {
    tulia_rt_panic("RT0006", problem);
    return new TuliaBigFloat{.value = tulia::bigint::BigFloat{}};
  }
  return handle_of(std::move(*result));
}

/// @brief Reads a floating-point number, rounding once.
/// @tparam Float `float` or `double`.
/// @param text All of the number, with an optional sign.
/// @param out Receives it.
/// @return 1, or 0 when it is too large, or -1 when @p text is something else.
template <class Float> int32_t parse_float(std::string_view text, Float& out) {
  // from_chars takes no '+', which a number may have in front.
  if (text.size() > 1 && text[0] == '+' && text[1] != '-')
    text.remove_prefix(1);
  const char* const end = text.data() + text.size();
  Float value{};
  // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage): `end` is its end
  const auto res = std::from_chars(text.data(), end, value);
  if (res.ptr != end || (res.ec != std::errc{} && res.ec != std::errc::result_out_of_range))
    return -1;
  if (res.ec == std::errc::result_out_of_range) {
    // from_chars does not tell overflow from underflow; strtod does.
    if constexpr (std::is_same_v<Float, float>)
      value = std::strtof(std::string(text).c_str(), nullptr);
    else
      value = std::strtod(std::string(text).c_str(), nullptr);
    if (std::abs(value) > Float{1})
      return 0;
  }
  out = value;
  return 1;
}

} // namespace

// Documented in rt_bigint.h.
/// @cond
extern "C" {

TuliaBigInt* tulia_rt_bigint_from_i64(int64_t value) {
  return new TuliaBigInt{.value = tulia::BigInt(value)};
}

TuliaBigInt* tulia_rt_bigint_from_str(const char* text) {
  if (text == nullptr)
    return new TuliaBigInt{.value = tulia::BigInt{}};
  auto parsed = tulia::BigInt::parse(text);
  if (!parsed) {
    tulia_rt_panic("RT0000", "malformed bigint literal");
    return new TuliaBigInt{.value = tulia::BigInt{}};
  }
  return new TuliaBigInt{.value = std::move(*parsed)};
}

TuliaBigInt* tulia_rt_bigint_from_decimal(const char* text, int64_t len) {
  return tulia_rt_bigint_from_str(std::string(text, static_cast<std::size_t>(len)).c_str());
}

int64_t tulia_rt_bigint_to_decimal(const TuliaBigInt* value, uint8_t* buf, int64_t cap) {
  const std::string text = value != nullptr ? value->value.to_string() : std::string("0");
  const auto len = static_cast<int64_t>(text.size());
  if (len <= cap)
    std::ranges::copy(text, buf);
  return len;
}

int32_t tulia_rt_parse_f64(const char* text, int64_t len, double* out) {
  return parse_float({text, static_cast<std::size_t>(len)}, *out);
}

int32_t tulia_rt_parse_f32(const char* text, int64_t len, float* out) {
  return parse_float({text, static_cast<std::size_t>(len)}, *out);
}

int64_t tulia_rt_format_f64(double value, uint8_t* buf) {
  std::array<char, tulia::runtime::kShortestRoom> digits{};
  const std::string_view text(digits.data(),
                              tulia::runtime::write_shortest(std::fabs(value), digits));
  char* const first = reinterpret_cast<char*>(buf);
  char* end = first;
  if (std::signbit(value))
    *end++ = '-';
  end = std::ranges::copy(text, end).out;
  if (text.find_first_of(".e") == std::string_view::npos) {
    *end++ = '.';
    *end++ = '0';
  }
  return end - first;
}

TuliaBigInt* tulia_rt_bigint_clone(const TuliaBigInt* src) {
  if (src == nullptr)
    return new TuliaBigInt{.value = tulia::BigInt{}};
  return new TuliaBigInt{.value = src->value};
}

void tulia_rt_bigint_drop(TuliaBigInt* val) {
  delete val;
}

TuliaBigInt* tulia_rt_bigint_add(const TuliaBigInt* a, const TuliaBigInt* b) {
  return new TuliaBigInt{.value = a->value + b->value};
}

TuliaBigInt* tulia_rt_bigint_sub(const TuliaBigInt* a, const TuliaBigInt* b) {
  return new TuliaBigInt{.value = a->value - b->value};
}

TuliaBigInt* tulia_rt_bigint_mul(const TuliaBigInt* a, const TuliaBigInt* b) {
  return new TuliaBigInt{.value = a->value * b->value};
}

TuliaBigInt* tulia_rt_bigint_div(const TuliaBigInt* a, const TuliaBigInt* b) {
  auto res = a->value.checked_div(b->value);
  if (!res) {
    tulia_rt_panic("RT0001", "bigint division by zero");
    return new TuliaBigInt{.value = tulia::BigInt{}};
  }
  return new TuliaBigInt{.value = std::move(*res)};
}

TuliaBigInt* tulia_rt_bigint_and(const TuliaBigInt* a, const TuliaBigInt* b) {
  return new TuliaBigInt{.value = a->value & b->value};
}

TuliaBigInt* tulia_rt_bigint_or(const TuliaBigInt* a, const TuliaBigInt* b) {
  return new TuliaBigInt{.value = a->value | b->value};
}

TuliaBigInt* tulia_rt_bigint_xor(const TuliaBigInt* a, const TuliaBigInt* b) {
  return new TuliaBigInt{.value = a->value ^ b->value};
}

TuliaBigInt* tulia_rt_bigint_shl(const TuliaBigInt* a, const TuliaBigInt* amount) {
  // 2^30 bits is 128 MiB; more is a mistake rather than a number.
  const tulia::BigInt limit(std::int64_t{1} << 30);
  if (amount->value.is_negative() || amount->value > limit)
    tulia_rt_panic("RT0005", "bigint shift amount out of range");
  const auto bits = static_cast<std::size_t>(tulia_rt_bigint_to_i64(amount));
  return new TuliaBigInt{.value = a->value << bits};
}

TuliaBigInt* tulia_rt_bigint_shr(const TuliaBigInt* a, const TuliaBigInt* amount) {
  if (amount->value.is_negative())
    tulia_rt_panic("RT0005", "bigint shift amount out of range");
  // Past every bit only the sign is left.
  const tulia::BigInt limit(std::int64_t{1} << 30);
  const auto bits = static_cast<std::size_t>(
      amount->value > limit ? std::int64_t{1} << 30 : tulia_rt_bigint_to_i64(amount));
  return new TuliaBigInt{.value = a->value >> bits};
}

TuliaBigInt* tulia_rt_bigint_not(const TuliaBigInt* a) {
  return new TuliaBigInt{.value = ~a->value};
}

TuliaBigInt* tulia_rt_bigint_mod(const TuliaBigInt* a, const TuliaBigInt* b) {
  auto res = a->value.checked_mod(b->value);
  if (!res) {
    tulia_rt_panic("RT0001", "bigint modulo by zero");
    return new TuliaBigInt{.value = tulia::BigInt{}};
  }
  return new TuliaBigInt{.value = std::move(*res)};
}

TuliaBigInt* tulia_rt_bigint_pow(const TuliaBigInt* base, const TuliaBigInt* exp) {
  // 2^30 bits is 128 MiB; more is a mistake rather than a number.
  auto res = base->value.checked_pow(exp->value, std::int64_t{1} << 30);
  if (!res) {
    tulia_rt_panic("RT0005", exp->value.is_negative() ? "negative exponent of a bigint"
                                                      : "bigint exponent out of range");
    return new TuliaBigInt{.value = tulia::BigInt{}};
  }
  return new TuliaBigInt{.value = std::move(*res)};
}

TuliaBigInt* tulia_rt_bigint_neg(const TuliaBigInt* a) {
  return new TuliaBigInt{.value = -(a->value)};
}

int32_t tulia_rt_bigint_cmp(const TuliaBigInt* a, const TuliaBigInt* b) {
  const auto ord = a->value <=> b->value;
  if (ord < 0)
    return -1;
  if (ord > 0)
    return 1;
  return 0;
}

int64_t tulia_rt_bigint_to_i64(const TuliaBigInt* a) {
  if (a == nullptr)
    return 0;
  if (auto v = a->value.to_i64())
    return *v;
  const auto words = a->value.to_twos_complement_words(64);
  return words.empty() ? 0 : static_cast<int64_t>(words[0]);
}

TuliaBigInt* tulia_rt_bigint_from_words(const uint64_t* words, int64_t count, int32_t is_signed) {
  return new TuliaBigInt{.value = tulia::BigInt::from_twos_complement_words(
                             {words, static_cast<std::size_t>(count)}, is_signed != 0)};
}

void tulia_rt_bigint_to_words(const TuliaBigInt* a, uint64_t* words, int64_t count) {
  const auto size = static_cast<std::size_t>(count);
  const auto limbs = a->value.to_twos_complement_words(size * 64);
  for (std::size_t i = 0; i < size; ++i)
    words[i] = i < limbs.size() ? limbs[i] : 0;
}

TuliaBigInt* tulia_rt_bigint_from_f64(double value) {
  if (!std::isfinite(value)) {
    tulia_rt_panic("RT0006", "cannot convert NaN or infinity to bigint");
    return new TuliaBigInt{.value = tulia::BigInt{}};
  }
  int exp = 0;
  const double fraction = std::frexp(std::trunc(value), &exp);
  // A double has 53 significant bits, so this is exact.
  const auto mantissa = static_cast<int64_t>(std::ldexp(fraction, 53));
  exp -= 53;
  tulia::BigInt result(mantissa);
  if (exp > 0)
    result = result * *tulia::BigInt(int64_t{2}).checked_pow(exp);
  else if (exp < 0)
    result = tulia::BigInt(mantissa / (int64_t{1} << std::min(-exp, 62)));
  return new TuliaBigInt{.value = std::move(result)};
}

double tulia_rt_bigint_to_f64(const TuliaBigInt* a) {
  return a->value.to_double();
}

float tulia_rt_bigint_to_f32(const TuliaBigInt* a) {
  return a->value.to_float();
}

TuliaBigRat* tulia_rt_bigrat_from_i64(int64_t num, int64_t den) {
  auto res = tulia::bigint::BigRat::make(tulia::BigInt(num), tulia::BigInt(den));
  if (!res) {
    tulia_rt_panic("RT0001", "bigrat division by zero");
    return new TuliaBigRat{.value = tulia::bigint::BigRat{}};
  }
  return new TuliaBigRat{.value = std::move(*res)};
}

TuliaBigRat* tulia_rt_bigrat_from_bigint(const TuliaBigInt* value) {
  return new TuliaBigRat{.value = tulia::bigint::BigRat(value->value)};
}

TuliaBigInt* tulia_rt_bigrat_num(const TuliaBigRat* a) {
  return new TuliaBigInt{.value = a->value.numerator()};
}

TuliaBigInt* tulia_rt_bigrat_den(const TuliaBigRat* a) {
  return new TuliaBigInt{.value = a->value.denominator()};
}

uint64_t tulia_rt_bigint_bit_len(const TuliaBigInt* a) {
  return a->value.bit_length();
}

double tulia_rt_bigrat_to_f64(const TuliaBigRat* a) {
  return a->value.to_double();
}

float tulia_rt_bigrat_to_f32(const TuliaBigRat* a) {
  return a->value.to_float();
}

double tulia_rt_bigfloat_to_f64(const TuliaBigFloat* a) {
  return a->value.to_double();
}

float tulia_rt_bigfloat_to_f32(const TuliaBigFloat* a) {
  return a->value.to_float();
}

TuliaBigRat* tulia_rt_bigrat_clone(const TuliaBigRat* src) {
  return src != nullptr ? new TuliaBigRat(*src) : tulia_rt_bigrat_from_i64(0, 1);
}

void tulia_rt_bigrat_drop(TuliaBigRat* val) {
  delete val;
}

TuliaBigRat* tulia_rt_bigrat_add(const TuliaBigRat* a, const TuliaBigRat* b) {
  return new TuliaBigRat{.value = a->value + b->value};
}

TuliaBigRat* tulia_rt_bigrat_sub(const TuliaBigRat* a, const TuliaBigRat* b) {
  return new TuliaBigRat{.value = a->value - b->value};
}

TuliaBigRat* tulia_rt_bigrat_mul(const TuliaBigRat* a, const TuliaBigRat* b) {
  return new TuliaBigRat{.value = a->value * b->value};
}

TuliaBigRat* tulia_rt_bigrat_div(const TuliaBigRat* a, const TuliaBigRat* b) {
  auto res = a->value.checked_div(b->value);
  if (!res) {
    tulia_rt_panic("RT0001", "bigrat division by zero");
    return new TuliaBigRat{.value = tulia::bigint::BigRat{}};
  }
  return new TuliaBigRat{.value = std::move(*res)};
}

TuliaBigRat* tulia_rt_bigrat_mod(const TuliaBigRat* a, const TuliaBigRat* b) {
  auto res = a->value.checked_mod(b->value);
  if (!res) {
    tulia_rt_panic("RT0001", "bigrat remainder by zero");
    return new TuliaBigRat{.value = tulia::bigint::BigRat{}};
  }
  return new TuliaBigRat{.value = std::move(*res)};
}

TuliaBigRat* tulia_rt_bigrat_neg(const TuliaBigRat* a) {
  return new TuliaBigRat{.value = -(a->value)};
}

int32_t tulia_rt_bigrat_cmp(const TuliaBigRat* a, const TuliaBigRat* b) {
  const auto ord = a->value <=> b->value;
  if (ord < 0)
    return -1;
  if (ord > 0)
    return 1;
  return 0;
}

void tulia_rt_fmt_bigint(TuliaString* out, const TuliaBigInt* value, const TuliaFmtSpec* spec) {
  const int radix = tulia::runtime::radix_of(spec);
  std::string digits = value->value.abs().to_string(radix).value_or("0");
  if (spec != nullptr && spec->kind == 'x')
    std::ranges::transform(digits, digits.begin(),
                           [](char c) { return c >= 'A' ? static_cast<char>(c - 'A' + 'a') : c; });
  tulia::runtime::append_number(*out, value->value.is_negative(), digits, radix, spec);
}

void tulia_rt_fmt_bigrat(TuliaString* out, const TuliaBigRat* value, const TuliaFmtSpec* spec) {
  append_decimal(*out, value->value.to_string(), spec);
}

TuliaBigFloat* tulia_rt_bigfloat_from_i64(int64_t value, int64_t digits) {
  return new TuliaBigFloat{.value = tulia::bigint::BigFloat(value, bits_for(digits))};
}

TuliaBigFloat* tulia_rt_bigfloat_from_f64(double value, int64_t digits) {
  if (!std::isfinite(value))
    tulia_rt_panic("RT0006", "cannot convert NaN or infinity to bigfloat");
  return new TuliaBigFloat{.value = tulia::bigint::BigFloat::from_double(value, bits_for(digits))};
}

TuliaBigFloat* tulia_rt_bigfloat_from_bigint(const TuliaBigInt* value, int64_t digits) {
  return handle_of(tulia::bigint::BigFloat(value->value, bits_for(digits)));
}

TuliaBigFloat* tulia_rt_bigfloat_clone(const TuliaBigFloat* src) {
  return src != nullptr ? new TuliaBigFloat(*src) : tulia_rt_bigfloat_from_i64(0, 0);
}

void tulia_rt_bigfloat_drop(TuliaBigFloat* val) {
  delete val;
}

TuliaBigFloat* tulia_rt_bigfloat_add(const TuliaBigFloat* a, const TuliaBigFloat* b) {
  return handle_of(a->value + b->value);
}

TuliaBigFloat* tulia_rt_bigfloat_sub(const TuliaBigFloat* a, const TuliaBigFloat* b) {
  return handle_of(a->value - b->value);
}

TuliaBigFloat* tulia_rt_bigfloat_mul(const TuliaBigFloat* a, const TuliaBigFloat* b) {
  return handle_of(a->value * b->value);
}

TuliaBigFloat* tulia_rt_bigfloat_div(const TuliaBigFloat* a, const TuliaBigFloat* b) {
  auto res = a->value.checked_div(b->value);
  if (!res) {
    tulia_rt_panic("RT0001", "bigfloat division by zero");
    return new TuliaBigFloat{.value = tulia::bigint::BigFloat{}};
  }
  return handle_of(std::move(*res));
}

TuliaBigFloat* tulia_rt_bigfloat_mod(const TuliaBigFloat* a, const TuliaBigFloat* b) {
  auto res = a->value.checked_mod(b->value);
  if (!res) {
    tulia_rt_panic("RT0001", "bigfloat remainder by zero");
    return new TuliaBigFloat{.value = tulia::bigint::BigFloat{}};
  }
  return handle_of(std::move(*res));
}

TuliaBigFloat* tulia_rt_bigfloat_neg(const TuliaBigFloat* a) {
  return new TuliaBigFloat{.value = -(a->value)};
}

TuliaBigFloat* tulia_rt_bigfloat_sqrt(const TuliaBigFloat* a) {
  return handle_of(a->value.checked_sqrt(), "square root of a negative bigfloat");
}

TuliaBigFloat* tulia_rt_bigfloat_exp(const TuliaBigFloat* a) {
  return handle_of(a->value.checked_exp(), "bigfloat out of range: it is above 2 ** (2 ** 31)");
}

TuliaBigFloat* tulia_rt_bigfloat_ln(const TuliaBigFloat* a) {
  return handle_of(a->value.checked_ln(), "logarithm of a bigfloat that is not above 0");
}

TuliaBigFloat* tulia_rt_bigfloat_log2(const TuliaBigFloat* a) {
  return handle_of(a->value.checked_log2(), "logarithm of a bigfloat that is not above 0");
}

TuliaBigFloat* tulia_rt_bigfloat_log10(const TuliaBigFloat* a) {
  return handle_of(a->value.checked_log10(), "logarithm of a bigfloat that is not above 0");
}

TuliaBigFloat* tulia_rt_bigfloat_log(const TuliaBigFloat* a, const TuliaBigFloat* base) {
  return handle_of(a->value.checked_log(base->value),
                   "logarithm of a bigfloat that is not above 0, or to a base that is 1 or not "
                   "above 0");
}

int32_t tulia_rt_bigfloat_cmp(const TuliaBigFloat* a, const TuliaBigFloat* b) {
  const auto ord = a->value <=> b->value;
  if (ord < 0)
    return -1;
  if (ord > 0)
    return 1;
  return 0;
}

void tulia_rt_fmt_bigfloat(TuliaString* out, const TuliaBigFloat* value, const TuliaFmtSpec* spec) {
  const bool is_fixed = spec != nullptr && (spec->precision >= 0 || spec->kind == 'f');
  append_decimal(*out,
                 is_fixed ? value->value.to_fixed(
                                spec->precision < 0 ? 6 : static_cast<std::size_t>(spec->precision))
                          : value->value.to_string(),
                 spec);
}

} // extern "C"
/// @endcond
