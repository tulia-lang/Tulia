/// @file
/// @brief The generator of valid programs.
///
/// A phase that adds a feature to the language adds it here: a new kind of type in make_type(), of
/// value in value() or calculate(), of statement in statement().

#include "generator.hpp"

#include "generator_impl.hpp"
#include "specifiers.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>
#include <iterator>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace slang::fuzz {

std::uint64_t Choices::bits(std::size_t bytes) {
  std::uint64_t value = 0;
  for (std::size_t i = 0; i < bytes && !empty(); ++i)
    value = value << 8U | bytes_[at_++];
  return value;
}

std::uint32_t Choices::below(std::uint32_t count) {
  if (count <= 1)
    return 0;
  return static_cast<std::uint32_t>(bits(count <= 256 ? 1 : 4) % count);
}

bool Choices::chance(std::uint32_t percent) {
  return !empty() && below(100) >= 100 - percent;
}

namespace detail {

namespace {

/// Parts of every program.
constexpr std::string_view kPrelude =
    R"(import std.core;
import std.collections;
import std.sync;
fun pick![T](first: bool, a: T, b: T) -> T { if first { return a; } return b; }
fun larger![T: Numeric + Ord](a: T, b: T) -> T { if a > b { return a; } return b; }
struct Both![A: Copy, B: Copy] { a: A; b: B; fun swap(self: *Self) -> Both![B, A] { return Both![B, A].{ a: self.b, b: self.a }; } }
fun Both![A: Numeric + Ord + Copy, B: Copy].least(self: *Self, other: A) -> A { if self.a < other { return self.a; } return other; }
struct OwnedBag {
    label: String;
    items: collections.Vec![String];
    counts: collections.HashMap![String, i64];
    queue: collections.Deque![i64];
    total: i64;
    fun bump(self: *mut Self, tag: str, n: i64) {
        self.label.extend(tag);
        self.items.push(String(tag));
        _ = self.counts.insert(String(tag), n);
        self.queue.push_back(n);
        self.total += n;
    }
    fun drop(self: *mut Self) { self.total = 0; }
}
fun try_checked(a: i64, b: i64) -> core.Result![i64, i64] {
    if b == 0 { return core.Result.Err(a); }
    return core.Result.Ok(a / b);
}
fun try_chain(a: i64, b: i64) -> core.Result![i64, i64] {
    const q = try_checked(a, b)?;
    return core.Result.Ok(q + 1);
}
)";

/// @brief Computes `simple_lang` arithmetic shift right on `i64` for the independent oracle.
/// @param lhs Left operand.
/// @param rhs Shift count.
/// @return Result matching `simple_lang`'s clamped-shift semantics.
std::int64_t oracle_ashr(std::int64_t lhs, std::int64_t rhs) {
  const auto u = static_cast<std::uint64_t>(rhs);
  const unsigned shift = u >= 64U ? 63U : static_cast<unsigned>(u);
  return lhs >> shift;
}

/// @brief Computes `simple_lang` shift left on `i64` for the independent oracle.
/// @param lhs Left operand.
/// @param rhs Shift count.
/// @return Result matching `simple_lang`'s zero-on-overshift semantics.
std::int64_t oracle_shl(std::int64_t lhs, std::int64_t rhs) {
  const auto u = static_cast<std::uint64_t>(rhs);
  if (u >= 64U)
    return 0;
  return static_cast<std::int64_t>(static_cast<std::uint64_t>(lhs) << u);
}

/// @brief Computes `simple_lang` unsigned shift right on `u64` for the independent oracle.
/// @param lhs Left operand.
/// @param rhs Shift count.
/// @return Result matching `simple_lang`'s zero-on-overshift semantics.
std::uint64_t oracle_lshr(std::uint64_t lhs, std::uint64_t rhs) {
  return rhs >= 64U ? 0U : (lhs >> rhs);
}

/// @brief Computes `u64` left bit rotation matching `u64.rotl`.
/// @param value Value to rotate.
/// @param count Rotation count.
/// @return Rotated value.
std::uint64_t oracle_rotl(std::uint64_t value, std::uint64_t count) {
  const auto r = static_cast<unsigned>(count % 64U);
  return r == 0U ? value : (value << r) | (value >> (64U - r));
}

/// @brief Computes exact `i64` power for small non-overflowing exponents.
/// @param base Base.
/// @param exp Non-negative exponent.
/// @return `base ** exp`.
std::int64_t oracle_pow(std::int64_t base, std::int64_t exp) {
  std::int64_t res = 1;
  std::int64_t cur = base;
  std::int64_t e = exp;
  while (e > 0) {
    if ((e & 1) != 0)
      res *= cur;
    e >>= 1;
    if (e > 0)
      cur *= cur;
  }
  return res;
}

} // namespace

std::string Generator::run() {
  make_numbers();
  for (std::uint32_t i = choices_.below(6); i > 0; --i)
    make_type();
  for (std::uint32_t i = choices_.below(5); i > 0; --i)
    make_function();
  for (int i = 0; i < 4; ++i)
    make_probe();
  make_const_oracle();
  make_int_oracle();
  make_bigint_oracle();
  make_main();
  return std::string(kPrelude) + declarations_ + body_;
}

void Generator::make_numbers() {
  types_.push_back({.shape = Shape::Bool, .name = "bool"});
  for (const unsigned width : {64U, 8U, 16U, 24U, 32U, 37U, 100U, 128U, 192U, 256U}) {
    types_.push_back({.shape = Shape::Int,
                      .name = std::format("i{}", width),
                      .width = width,
                      .is_signed = true});
    types_.push_back({.shape = Shape::Int, .name = std::format("u{}", width), .width = width});
  }
  types_.push_back({.shape = Shape::Float, .name = "f64", .width = 64});
  types_.push_back({.shape = Shape::Float, .name = "f32", .width = 32});
  scalars_ = types_.size();
  types_.push_back({.shape = Shape::Unit, .name = "()"});
}

TypeId Generator::packed_part() {
  const TypeId type = any_type();
  return type < scalars_ || types_[type].is_packed ? type : type % scalars_;
}

void Generator::make_type() {
  Type type;
  const std::size_t number = types_.size();
  switch (choices_.below(5)) {
  case 0: {
    type.shape = Shape::Struct;
    type.name = std::format("S{}", number);
    type.is_packed = choices_.chance(40);
    note(type.is_packed ? "packed_struct" : "struct");
    declarations_ += std::format("{}struct {} {{ ", type.is_packed ? "packed " : "", type.name);
    for (std::uint32_t i = 0, n = 1 + choices_.below(4); i < n; ++i) {
      type.parts.push_back(type.is_packed ? packed_part() : any_type());
      declarations_ += std::format("f{}: {}; ", i, types_[type.parts.back()].name);
    }
    declarations_ += "}\n";
    break;
  }
  case 1: {
    type.shape = Shape::Enum;
    type.name = std::format("E{}", number);
    note("enum");
    declarations_ += std::format("enum {} {{ ", type.name);
    for (std::uint32_t i = 0, n = 2 + choices_.below(3); i < n; ++i) {
      std::vector<TypeId> payload(choices_.below(3));
      declarations_ += std::format("{}V{}", i == 0 ? "" : ", ", i);
      for (std::size_t p = 0; p < payload.size(); ++p) {
        payload[p] = any_type();
        declarations_ += (p == 0 ? "(" : ", ") + types_[payload[p]].name;
      }
      declarations_ += payload.empty() ? "" : ")";
      type.variants.push_back(std::move(payload));
    }
    declarations_ += " }\n";
    break;
  }
  case 2:
    type.shape = Shape::Array;
    note("array");
    type.width = 1 + choices_.below(6);
    type.parts = {any_type()};
    type.name = std::format("[{}]{}", type.width, types_[type.parts[0]].name);
    break;
  case 3: {
    type.shape = Shape::Simd;
    note("simd");
    constexpr std::array<unsigned, 4> kLanes{2, 4, 8, 16};
    type.width = kLanes[choices_.below(kLanes.size())];
    std::vector<TypeId> valid_elems;
    for (TypeId tid = 1; tid < scalars_; ++tid) {
      const Type& st = types_[tid];
      if (st.shape == Shape::Float ||
          (st.shape == Shape::Int &&
           (st.width == 8 || st.width == 16 || st.width == 32 || st.width == 64)))
        valid_elems.push_back(tid);
    }
    const TypeId elem = valid_elems[choices_.below(static_cast<std::uint32_t>(valid_elems.size()))];
    type.parts = {elem};
    type.name = std::format("Simd![{}, {}]", types_[elem].name, type.width);
    break;
  }
  default:
    type.shape = Shape::Tuple;
    note("tuple");
    type.parts = {any_type(), any_type()};
    type.name = std::format("({}, {})", types_[type.parts[0]].name, types_[type.parts[1]].name);
    break;
  }
  // Copying a value is a step too, so it must stay small.
  if (type.name.size() < 80)
    types_.push_back(std::move(type));
}

Generator::Wide Generator::most_of(const Type& type) {
  const unsigned size = type.width - (type.is_signed ? 1 : 0);
  return (Wide{1} << (size - 1)) - 1 + (Wide{1} << (size - 1));
}

std::string Generator::decimal(Wide value, bool negative) {
  std::string digits;
  do {
    digits.insert(digits.begin(), static_cast<char>('0' + static_cast<int>(value % 10)));
    value /= 10;
  } while (value != 0);
  return (negative ? "-" : "") + digits;
}

std::string Generator::number(const Type& type) {
  if (type.width > 128) {
    note("wide_int");
    switch (choices_.below(6)) {
    case 0:
      return std::to_string(choices_.below(8));
    case 1:
      return most(type);
    case 2:
      return type.is_signed ? least(type) : std::format("({} - 1)", most(type));
    case 3:
      return std::format("((1 as {}) << {})", type.name,
                         choices_.below(type.width - (type.is_signed ? 2 : 1)));
    case 4: {
      const auto small = choices_.below(16);
      return type.is_signed && small != 0 ? std::format("-{}", small) : std::to_string(small);
    }
    default: {
      const std::uint64_t hi = choices_.bits(8) & 0x7FFF'FFFF'FFFF'FFFFULL;
      const std::uint64_t lo = choices_.bits(8);
      return std::format("((({} as {}) << 128) | ({} as {}))", hi, type.name, lo, type.name);
    }
    }
  }
  const unsigned size = type.width - (type.is_signed ? 1 : 0);
  const Wide most = most_of(type);
  Wide value = 0;
  bool negative = false;
  switch (choices_.below(6)) {
  case 0:
    value = choices_.below(4);
    break;
  case 1:
    value = most;
    break;
  case 2:
    value = type.is_signed ? most + 1 : most - 1;
    negative = type.is_signed;
    break;
  case 3:
    value = Wide{1} << choices_.below(size);
    break;
  case 4:
    value = choices_.below(16);
    negative = type.is_signed && value != 0;
    break;
  default:
    value = (Wide{choices_.bits(8)} << 64U | choices_.bits(8)) & most;
    break;
  }
  return decimal(value, negative);
}

std::string Generator::place(TypeId type, bool to_change) {
  std::vector<std::string> found;
  for (const Variable& v : variables_) {
    if (v.can_change || !to_change)
      find_places(v.type, v.name, type, found, 0);
  }
  if (found.empty())
    return {};
  return found[choices_.below(static_cast<std::uint32_t>(found.size()))];
}

void Generator::find_places(TypeId in, const std::string& path, TypeId type,
                            std::vector<std::string>& found, unsigned depth) {
  if (in == type)
    found.push_back(path);
  const Type& t = types_[in];
  if (depth == 3)
    return;
  if (t.shape == Shape::Array) {
    find_places(t.parts[0], std::format("{}[{}]", path, index(t.width, depth)), type, found,
                depth + 1);
  } else if (t.shape == Shape::Struct || t.shape == Shape::Tuple) {
    for (std::size_t i = 0; i < t.parts.size(); ++i)
      find_places(t.parts[i], std::format("{}.{}{}", path, t.shape == Shape::Struct ? "f" : "", i),
                  type, found, depth + 1);
  }
}

std::string Generator::index(unsigned length, unsigned depth) {
  // Only from variables: finding places writes many that are not used.
  if (depth == 0 && !counters_.empty() && choices_.chance(50))
    return std::format("({} as usize) % {}", counters_.back(), length);
  return std::to_string(choices_.below(length));
}

std::string Generator::value(TypeId id, unsigned depth) {
  if (const bool simple = depth >= kMostDepth || choices_.empty() || is_full(); !simple) {
    const std::string inner = combine(id, depth + 1);
    if (!inner.empty())
      return inner;
  }
  if (choices_.below(3) != 0) {
    if (std::string found = place(id, false); !found.empty())
      return found;
  }
  return literal(id, depth + 1);
}

std::string Generator::literal(TypeId id, unsigned depth) {
  const Type type = types_[id];
  switch (type.shape) {
  case Shape::Bool:
    return choices_.below(2) != 0 ? "true" : "false";
  case Shape::Int:
    return type.width > 128 ? std::format("({} as {})", number(type), type.name)
                            : std::format("({} as {})", number(type), type.name);
  case Shape::Unit:
    note("unit");
    return "()";
  case Shape::Float: {
    constexpr std::array kFloats{"0.0", "1.0", "-1.5", "0.1", "1e30", "3e-5"};
    return std::format("({} as {})", kFloats[choices_.below(kFloats.size())], type.name);
  }
  case Shape::Array: {
    if (choices_.chance(30))
      return std::format("[{}; {}]", value(type.parts[0], depth), type.width);
    return "[" + values(std::vector(type.width, type.parts[0]), depth) + "]";
  }
  case Shape::Simd: {
    if (choices_.below(2) != 0)
      return std::format("{}.splat({})", type.name, value(type.parts[0], depth));
    return std::format("{}.from_array([{}])", type.name,
                       values(std::vector(type.width, type.parts[0]), depth));
  }
  case Shape::Tuple:
    return "(" + values(type.parts, depth) + ")";
  case Shape::Struct: {
    std::string out = type.name + ".{ ";
    for (std::size_t i = 0; i < type.parts.size(); ++i)
      out += std::format("{}f{}: {}", i == 0 ? "" : ", ", i, value(type.parts[i], depth));
    return out + " }";
  }
  case Shape::Enum: {
    const auto v = choices_.below(static_cast<std::uint32_t>(type.variants.size()));
    std::string out = std::format("{}.V{}", type.name, v);
    if (!type.variants[v].empty())
      out += "(" + values(type.variants[v], depth) + ")";
    return out;
  }
  }
  std::abort();
}

std::string Generator::values(const std::vector<TypeId>& types, unsigned depth) {
  std::string out;
  for (const TypeId type : types)
    out += (out.empty() ? "" : ", ") + value(type, depth);
  return out;
}

std::string Generator::combine(TypeId id, unsigned depth) {
  const std::string& name = types_[id].name;
  switch (choices_.below(10)) {
  case 0:
    return {};
  case 1:
    note("if_expr");
    return std::format("(if {} {{ yield {}; }} else {{ yield {}; }})", value(0, depth),
                       value(id, depth), value(id, depth));
  case 2:
    note("match_expr");
    return match(id, depth);
  case 3:
    return call(id, depth);
  case 4:
    note("generic_call");
    return std::format("pick![{}]({}, {}, {})", name, value(0, depth), value(id, depth),
                       value(id, depth));
  case 5: {
    note("generic_call");
    const TypeId other = any_type();
    return std::format("Both![{0}, {1}].{{ a: {2}, b: {3} }}.swap().b", name, types_[other].name,
                       value(id, depth), value(other, depth));
  }
  default:
    return calculate(id, depth);
  }
}

std::string Generator::calculate(TypeId id, unsigned depth) {
  const Type type = types_[id];
  if (type.shape == Shape::Bool) {
    if (choices_.below(3) == 0) {
      constexpr std::array kLogic{"and", "or"};
      return std::format("({} {} {})", value(id, depth), kLogic[choices_.below(2)],
                         value(id, depth));
    }
    if (choices_.below(5) == 0)
      return std::format("(not {})", value(id, depth));
    if (choices_.below(3) == 0) {
      if (std::string related = compare_related(int_type()); !related.empty())
        return related;
    }
    const TypeId side = choices_.below(static_cast<std::uint32_t>(scalars_));
    constexpr std::array kCompare{"==", "!=", "<", "<=", ">", ">="};
    return std::format("({} {} {})", value(side, depth),
                       kCompare[choices_.below(side == 0 ? 2 : 6)], value(side, depth));
  }
  if (type.shape == Shape::Float) {
    note("float_op");
    constexpr std::array kOperators{"+", "-", "*", "/"};
    switch (choices_.below(6)) {
    case 4:
      return std::format("({} as {})", value(int_type(), depth), type.name);
    case 5:
      return std::format("(-{})", value(id, depth));
    default:
      return std::format("({} {} {})", value(id, depth), kOperators[choices_.below(4)],
                         value(id, depth));
    }
  }
  if (type.shape == Shape::Simd) {
    note("simd_op");
    const Type& elem = types_[type.parts[0]];
    if (elem.shape == Shape::Float) {
      constexpr std::array kOps{"+", "-", "*", "/"};
      switch (choices_.below(7)) {
      case 4:
        return std::format("(-{})", value(id, depth));
      case 5:
        return std::format("{}.set({}, {})", value(id, depth), choices_.below(type.width),
                           value(type.parts[0], depth));
      case 6: {
        std::string mask;
        for (unsigned i = 0; i < type.width; ++i)
          mask += std::format("{}{}", i == 0 ? "" : ", ", choices_.below(type.width * 2));
        return std::format("{}.shuffle({}, [{}])", value(id, depth), value(id, depth), mask);
      }
      default:
        return std::format("({} {} {})", value(id, depth), kOps[choices_.below(4)],
                           value(id, depth));
      }
    }
    const auto small_vec = [&] {
      return std::format("({} & {}.splat(7 as {}))", value(id, depth), type.name, elem.name);
    };
    switch (choices_.below(10)) {
    case 0:
      return std::format("(~{})", value(id, depth));
    case 1:
      return std::format("{}.wrapping_neg()", value(id, depth));
    case 2: {
      constexpr std::array kMethods{"add", "sub", "mul"};
      return std::format("{}.wrapping_{}({})", value(id, depth), kMethods[choices_.below(3)],
                         value(id, depth));
    }
    case 3:
      return std::format("({} {} {})", small_vec(), choices_.below(2) != 0 ? "+" : "*",
                         small_vec());
    case 4:
      return std::format("{}.set({}, {})", value(id, depth), choices_.below(type.width),
                         value(type.parts[0], depth));
    case 5: {
      std::string mask;
      for (unsigned i = 0; i < type.width; ++i)
        mask += std::format("{}{}", i == 0 ? "" : ", ", choices_.below(type.width * 2));
      return std::format("{}.shuffle({}, [{}])", value(id, depth), value(id, depth), mask);
    }
    default: {
      constexpr std::array kOps{"&", "|", "^", "<<", ">>"};
      return std::format("({} {} {})", value(id, depth), kOps[choices_.below(5)], value(id, depth));
    }
    }
  }
  if (type.shape != Shape::Int)
    return {};
  if (type.width > 128)
    note("wide_int_op");
  // Results that do not fit stop a checked build, so `+` and the like get small operands, and the
  // methods get any.
  const auto small = [&] {
    return std::format("({} & 7)", value(id, depth));
  };
  switch (choices_.below(20)) {
  case 0:
    return std::format("(~{})", value(id, depth));
  case 1:
    return std::format("{}.wrapping_neg()", value(id, depth));
  case 2:
  case 3: {
    // Any scalar converts to an integer.
    const TypeId from = choices_.below(static_cast<std::uint32_t>(scalars_));
    return std::format("({} as {})", value(from, depth), type.name);
  }
  case 4:
    return std::format("({} ** {})", small(), choices_.below(3));
  case 5:
    return std::format("larger![{}]({}, {})", type.name, value(id, depth), value(id, depth));
  case 6:
    // Neither 0 nor -1.
    return std::format("({} / ({} | 2 & 3))", value(id, depth), small());
  case 7:
    // An odd number is not 0.
    return std::format("({} % ({} | 1))", value(id, depth), value(id, depth));
  case 8:
    return std::format("({} {} {})", small(), choices_.below(2) != 0 ? "+" : "*", small());
  case 9:
    return std::format("(({} | 8) - {})", small(), small());
  case 10: {
    constexpr std::array kMethods{"add", "sub", "mul"};
    return std::format("{}.wrapping_{}({})", value(id, depth), kMethods[choices_.below(3)],
                       value(id, depth));
  }
  case 11:
  case 12: {
    constexpr std::array kMethods{"add", "sub", "mul", "div"};
    return std::format("{}.checked_{}({}).unwrap_or({})", value(id, depth),
                       kMethods[choices_.below(4)], value(id, depth), value(id, depth));
  }
  case 13:
    return std::format("{}.checked_neg().unwrap_or({})", value(id, depth), value(id, depth));
  case 14:
    return std::format("{}.checked_as![{}]().unwrap_or({})", value(int_type(), depth), type.name,
                       value(id, depth));
  case 15: {
    const TypeId other = any_type();
    return std::format("Both![{0}, {1}].{{ a: {2}, b: {3} }}.least({4})", type.name,
                       types_[other].name, value(id, depth), value(other, depth), value(id, depth));
  }
  case 16:
    return std::format("{}.{}({})", value(id, depth), choices_.below(2) != 0 ? "rotl" : "rotr",
                       value(id, depth));
  default: {
    constexpr std::array kOperators{"&", "|", "^", "<<", ">>"};
    return std::format("({} {} {})", value(id, depth), kOperators[choices_.below(5)],
                       value(id, depth));
  }
  }
}

std::string Generator::compare_related(TypeId id) {
  const std::string x = place(id, false);
  if (x.empty())
    return {};
  note("compare_related");
  const std::string& name = types_[id].name;
  const std::string by = std::format("({} as {})", 1 + choices_.below(3), name);
  constexpr std::array kCompare{">", "<", ">=", "<=", "==", "!="};
  const std::string_view compare = kCompare[choices_.below(6)];
  switch (choices_.below(5)) {
  case 0:
    return std::format("({}.wrapping_add({}) {} {})", x, by, compare, x);
  case 1:
    return std::format("({}.wrapping_sub({}) {} {})", x, by, compare, x);
  case 2:
    return std::format("({0}.wrapping_mul({1}) / {1} {2} {0})", x, by, compare);
  case 3:
    return std::format("({}.wrapping_neg() {} {})", x, compare, by);
  default:
    return std::format("(({0} << {1}) >> {1} {2} {0})", x, by, compare);
  }
}

std::string Generator::match(TypeId id, unsigned depth) {
  const TypeId on = any_type();
  const Type type = types_[on];
  std::string out = std::format("(match {} {{ ", value(on, depth));
  if (type.shape == Shape::Enum) {
    const std::size_t known = variables_.size();
    for (std::size_t v = 0; v < type.variants.size(); ++v) {
      out += std::format("{}{}.V{}", v == 0 ? "" : ", ", type.name, v);
      std::string names;
      for (const TypeId part : type.variants[v]) {
        const std::string name = fresh("m");
        names += (names.empty() ? "" : ", ") + name;
        variables_.push_back({name, part, false});
      }
      if (!names.empty())
        out += "(" + names + ")";
      out += " => " + value(id, depth);
      variables_.resize(known);
    }
  } else if (type.shape == Shape::Int) {
    // Different small numbers, then everything else
    for (std::uint32_t i = 0, n = choices_.below(4); i < n; ++i)
      out += std::format("{} => {}, ", i, value(id, depth));
    out += "_ => " + value(id, depth);
  } else if (type.shape == Shape::Bool) {
    out += std::format("true => {}, false => {}", value(id, depth), value(id, depth));
  } else {
    return {};
  }
  return out + " })";
}

std::string Generator::call(TypeId id, unsigned depth) {
  std::vector<const Function*> fitting;
  for (const Function& f : functions_) {
    if (f.result == id && (cost_ + f.cost) * repeats_ <= kMostSteps)
      fitting.push_back(&f);
  }
  if (fitting.empty())
    return {};
  const Function& f = *fitting[choices_.below(static_cast<std::uint32_t>(fitting.size()))];
  cost_ += f.cost * repeats_;
  return std::format("{}({})", f.name, arguments(f, depth));
}

std::string Generator::arguments(const Function& f, unsigned depth) {
  std::vector<std::string> by_place;
  std::vector<std::string> by_name;
  bool takes_names = false;
  for (const Param& p : f.params) {
    if (p.has_default && choices_.below(2) == 0)
      continue;
    takes_names = takes_names || p.has_default || choices_.chance(20);
    if (takes_names)
      by_name.push_back(std::format("{}: {}", p.name, value(p.type, depth)));
    else
      by_place.push_back(value(p.type, depth));
  }
  // Without names for the required parameters, variadic arguments can follow before named defaults.
  const bool all_placed =
      std::ranges::count(f.params, false, &Param::has_default) == std::ranges::ssize(by_place);
  if (f.rest && all_placed) {
    note("variadic");
    const std::string more = values(std::vector(choices_.below(4), *f.rest), depth);
    if (!more.empty())
      by_place.push_back(choices_.chance(30) ? "...[" + more + "]" : more);
  }
  for (std::size_t i = by_name.size(); i > 1; --i)
    std::swap(by_name[i - 1], by_name[choices_.below(static_cast<std::uint32_t>(i))]);
  std::string out;
  for (const auto& list : {by_place, by_name}) {
    for (const std::string& argument : list)
      out += (out.empty() ? "" : ", ") + argument;
  }
  return out;
}

void Generator::make_const_oracle() {
  note("const_oracle");
  const std::int64_t a = static_cast<std::int64_t>(choices_.below(50)) - 25;
  const std::int64_t b = 1 + static_cast<std::int64_t>(choices_.below(15));
  const auto c = static_cast<std::int64_t>(choices_.below(7));
  constexpr std::array<std::string_view, 6> kHalfFloats{"0.5",  "1.25", "-2.5",
                                                        "3.75", "4.0",  "-0.25"};
  const std::string_view fa = kHalfFloats[choices_.below(kHalfFloats.size())];
  const std::string_view fb = kHalfFloats[choices_.below(kHalfFloats.size())];
  const std::string ci = fresh("k_int_");
  const std::string cf = fresh("k_flt_");
  const std::string cb = fresh("k_bool_");
  declarations_ += std::format(
      "const {}: i64 = (({}) * ({}) + ({})) - (({}) / ({})) + (1 << {});\n", ci, a, b, c, a, b, c);
  declarations_ += std::format("const {}: f64 = ({}) * ({}) + ({}) - ({});\n", cf, fa, fb, fa, fb);
  declarations_ +=
      std::format("const {}: bool = (({}) > ({})) or (({}) < ({}));\n", cb, a, b, fa, fb);
  oracles_ += std::format("    {{ var oa: i64 = {}; var ob: i64 = {}; var oc: i64 = {};\n"
                          "      const ri = (oa * ob + oc) - (oa / ob) + (1 << oc);\n"
                          "      if {} != ri {{ panic(\"const int mismatch\"); }}\n"
                          "      var ofa: f64 = {}; var ofb: f64 = {};\n"
                          "      const rf = ofa * ofb + ofa - ofb;\n"
                          "      if {} != rf {{ panic(\"const float mismatch\"); }}\n"
                          "      const rb = (oa > ob) or (ofa < ofb);\n"
                          "      if {} != rb {{ panic(\"const bool mismatch\"); }} }}\n",
                          a, b, c, ci, fa, fb, cf, cb);
}

void Generator::make_int_oracle() {
  note("int_oracle");
  const auto pick_i64 = [&]() -> std::int64_t {
    constexpr std::array<std::int64_t, 8> kEdges{0,
                                                 1,
                                                 -1,
                                                 7,
                                                 -13,
                                                 1000003,
                                                 std::numeric_limits<std::int64_t>::max(),
                                                 std::numeric_limits<std::int64_t>::min()};
    if (choices_.below(2) == 0)
      return kEdges[choices_.below(kEdges.size())];
    return static_cast<std::int64_t>(choices_.bits(8));
  };
  const std::int64_t x = pick_i64();
  const std::int64_t y = pick_i64();
  constexpr std::array<std::int64_t, 7> kShifts{0, 1, 7, 63, 64, 100, -1};
  const std::int64_t sh = kShifts[choices_.below(kShifts.size())];
  const auto ux = static_cast<std::uint64_t>(x);
  const auto uy = static_cast<std::uint64_t>(y);
  const auto ush = static_cast<std::uint64_t>(sh);
  const auto wadd = static_cast<std::int64_t>(ux + uy);
  const auto wsub = static_cast<std::int64_t>(ux - uy);
  const auto wmul = static_cast<std::int64_t>(ux * uy);
  const std::int64_t ashr = oracle_ashr(x, sh);
  const std::int64_t shl = oracle_shl(x, sh);
  const std::uint64_t lshr = oracle_lshr(ux, ush);
  const std::uint64_t rotl = oracle_rotl(ux, ush);
  const std::int64_t pbase = static_cast<std::int64_t>(choices_.below(7)) - 3;
  const auto pexp = static_cast<std::int64_t>(choices_.below(10));
  const std::int64_t pval = oracle_pow(pbase, pexp);
  const std::int64_t d =
      (y == 0 || (x == std::numeric_limits<std::int64_t>::min() && y == -1)) ? 3 : y;
  const std::int64_t q = x / d;
  const std::int64_t r = x % d;
  const auto fmt_i64 = [](std::int64_t v) -> std::string {
    if (v == std::numeric_limits<std::int64_t>::min())
      return "i64.min()";
    return std::format("({} as i64)", v);
  };
  oracles_ +=
      std::format("    {{ var ox: i64 = {}; var oy: i64 = {}; var os: i64 = {};\n"
                  "      if ox.wrapping_add(oy) != {} {{ panic(\"oracle wadd\"); }}\n"
                  "      if ox.wrapping_sub(oy) != {} {{ panic(\"oracle wsub\"); }}\n"
                  "      if ox.wrapping_mul(oy) != {} {{ panic(\"oracle wmul\"); }}\n"
                  "      if (ox >> os) != {} {{ panic(\"oracle ashr\"); }}\n"
                  "      if (ox << os) != {} {{ panic(\"oracle shl\"); }}\n"
                  "      var oux: u64 = {} as u64; var ous: u64 = {} as u64;\n"
                  "      if (oux >> ous) != ({} as u64) {{ panic(\"oracle lshr\"); }}\n"
                  "      if oux.rotl(ous) != ({} as u64) {{ panic(\"oracle rotl\"); }}\n"
                  "      var pb: i64 = {}; var pe: i64 = {};\n"
                  "      if (pb ** pe) != {} {{ panic(\"oracle pow\"); }}\n"
                  "      var od: i64 = {};\n"
                  "      if (ox / od) != {} or (ox % od) != {} {{ panic(\"oracle divmod\"); }}\n"
                  "      var mmin: i64 = i64.min(); var neg1: i64 = -1;\n"
                  "      if (mmin % neg1) != 0 {{ panic(\"oracle min_rem\"); }} }}\n",
                  fmt_i64(x), fmt_i64(y), fmt_i64(sh), fmt_i64(wadd), fmt_i64(wsub), fmt_i64(wmul),
                  fmt_i64(ashr), fmt_i64(shl), ux, ush, lshr, rotl, fmt_i64(pbase), fmt_i64(pexp),
                  fmt_i64(pval), fmt_i64(d), fmt_i64(q), fmt_i64(r));
}

void Generator::make_bigint_oracle() {
  note("bigint_oracle");
  const std::int64_t a = static_cast<std::int64_t>(choices_.below(2000)) - 1000;
  const std::int64_t b = 1 + static_cast<std::int64_t>(choices_.below(500));
  const std::uint32_t exp = choices_.below(12);
  const std::uint64_t wlo = choices_.bits(8);
  const std::uint64_t whi = choices_.bits(4);
  oracles_ += std::format("    {{ var ba: i64 = {}; var bb: i64 = {}; var be: i64 = {};\n"
                          "      if ((ba + bb) as bigint) != (ba as bigint) + (bb as bigint) {{ "
                          "panic(\"big add\"); }}\n"
                          "      if ((ba * bb) as bigint) != (ba as bigint) * (bb as bigint) {{ "
                          "panic(\"big mul\"); }}\n"
                          "      if ((ba / bb) as bigint) != (ba as bigint) / (bb as bigint) {{ "
                          "panic(\"big div\"); }}\n"
                          "      if ((ba % bb) as bigint) != (ba as bigint) % (bb as bigint) {{ "
                          "panic(\"big mod\"); }}\n"
                          "      const pbase: i64 = (ba % 5) + 2;\n"
                          "      if ((pbase ** be) as bigint) != ((pbase as bigint) ** (be as "
                          "bigint)) {{ panic(\"big pow\"); }}\n"
                          "      var w1: u192 = (({} as u192) << 128) | ({} as u192);\n"
                          "      var w2: u192 = ({} as u192) + 7;\n"
                          "      if ((w1 + w2) as bigint) != (w1 as bigint) + (w2 as bigint) {{ "
                          "panic(\"wide big add\"); }}\n"
                          "      if ((w1 / w2) as bigint) != (w1 as bigint) / (w2 as bigint) {{ "
                          "panic(\"wide big div\"); }}\n"
                          "      if ((w1 % w2) as bigint) != (w1 as bigint) % (w2 as bigint) {{ "
                          "panic(\"wide big mod\"); }}\n"
                          "      const wr = w1.rotl(17 as u192);\n"
                          "      if wr.rotr(17 as u192) != w1 {{ panic(\"wide rot\"); }} }}\n",
                          a, b, exp, whi, wlo, b);
}

std::string Generator::fresh(std::string_view prefix) {
  return std::format("{}{}", prefix, names_++);
}

} // namespace detail

Tally empty_program_tally() {
  Tally tally;
  for (const std::string_view key : {
           "unit",
           "wide_int",
           "packed_struct",
           "struct",
           "enum",
           "array",
           "simd",
           "tuple",
           "if_expr",
           "match_expr",
           "generic_call",
           "variadic",
           "default_arg",
           "float_op",
           "simd_op",
           "wide_int_op",
           "compare_related",
           "try_op",
           "declare_zero",
           "if_stmt",
           "if_var",
           "loop_range",
           "loop_counted",
           "loop_long",
           "loop_array",
           "loop_then",
           "loop_finally",
           "match_stmt",
           "break_continue",
           "coro_call",
           "coro_closure",
           "select_stmt",
           "region_channel",
           "owned_fields_drop",
           "const_oracle",
           "int_oracle",
           "bigint_oracle",
           "multi_module",
       }) {
    tally[key] = 0;
  }
  return tally;
}

std::string generate_program(Choices& choices, Tally* tally) {
  return detail::Generator(choices, tally).run();
}

MultiModuleProgram generate_multi_module_program(Choices& choices, Tally* tally) {
  if (tally != nullptr)
    ++(*tally)["multi_module"];
  const std::int64_t delta = 1 + static_cast<std::int64_t>(choices.below(31));
  const std::int64_t count = 2 + static_cast<std::int64_t>(choices.below(6));
  const std::string lib = std::format(
      R"(fun hidden_step(ch: Chan![i64], base: i64) -> i64 {{
    ch <- base + {};
    return <- ch;
}}
pub struct Boxed![T: Copy] {{
    pub value: T;
    pub fun get(self: *Self) -> T {{ return self.value; }}
}}
pub fun run_generic![T: Numeric + Copy](start: T, n: i64) -> i64 {{
    const ch = Chan![i64](cap: 2);
    var acc: i64 = 0;
    for i <- 0..n {{
        const t = cor hidden_step(ch, i + (start as i64));
        acc += wait t;
    }}
    return acc;
}}
)",
      delta);
  const std::string main = std::format(
      R"(import lib;
fun main() {{
    const b = lib.Boxed![i64].{{ value: {} }};
    const sum = lib.run_generic![i64](b.get(), {});
    println(sum);
}}
)",
      delta, count);
  return {.lib = lib, .main = main};
}

} // namespace slang::fuzz
