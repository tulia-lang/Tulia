/// @file
/// @brief Statements and functions of generated programs.

#include "generator_impl.hpp"
#include "specifiers.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slang::fuzz::detail {

void Generator::line(std::string_view text) {
  body_ += std::string(4 * static_cast<std::size_t>(indent_), ' ');
  body_ += text;
  body_ += '\n';
}

void Generator::block(const std::string& head, std::uint64_t repeats) {
  const std::size_t known = variables_.size();
  line(head + " {");
  ++indent_;
  repeats_ *= repeats;
  statements();
  repeats_ /= repeats;
  --indent_;
  line("}");
  variables_.resize(known);
}

void Generator::statements() {
  for (std::uint32_t i = choices_.below(indent_ == 1 ? 8 : 4); i > 0; --i)
    statement();
}

void Generator::statement() {
  cost_ += repeats_;
  const bool can_nest = indent_ < 4 && !is_full() && cost_ < kMostSteps / 8;
  switch (choices_.below(can_nest ? 11 : 6)) {
  case 0:
  case 1:
  case 2:
    return declare();
  case 3:
  case 4:
    return assign();
  case 5:
    return jump();
  case 6:
    note("if_stmt");
    block(std::format("if {}", value(0)));
    body_.pop_back();
    body_ += choices_.below(2) != 0 ? " else" : "";
    if (!body_.ends_with("else")) {
      body_ += '\n';
      return;
    }
    return continue_block();
  case 7:
    return loop();
  case 8:
    return loop_over_array();
  case 9:
    note("match_stmt");
    return match_statement();
  default:
    return block("");
  }
}

void Generator::continue_block() {
  const std::size_t known = variables_.size();
  body_ += " {\n";
  ++indent_;
  statements();
  --indent_;
  line("}");
  variables_.resize(known);
}

void Generator::declare() {
  const TypeId type = any_type();
  const bool can_change = choices_.below(3) != 0;
  const std::string name = fresh("v");
  if (has_zero(type) && choices_.chance(15)) {
    note("declare_zero");
    line(std::format("var {}: {};", name, types_[type].name));
    variables_.push_back({name, type, true});
    return;
  }
  std::string init = value(type);
  const bool with_type = choices_.below(2) != 0;
  line(std::format("{} {}{} = {};", can_change ? "var" : "const", name,
                   with_type ? ": " + types_[type].name : "", init));
  variables_.push_back({name, type, can_change});
}

void Generator::assign() {
  const TypeId type = any_type();
  const std::string to = place(type, true);
  if (to.empty())
    return declare();
  std::string_view op = "=";
  if (types_[type].shape == Shape::Int) {
    constexpr std::array kOperators{"=", "+=", "-=", "*=", "&=", "|=", "^=", "<<=", ">>="};
    op = kOperators[choices_.below(kOperators.size())];
    if (op == "+=" || op == "-=" || op == "*=")
      return calculate_into(to, type, op);
  } else if (types_[type].shape == Shape::Float) {
    constexpr std::array kOperators{"=", "+=", "-=", "*=", "/="};
    op = kOperators[choices_.below(kOperators.size())];
  } else if (types_[type].shape == Shape::Simd) {
    const Type& elem = types_[types_[type].parts[0]];
    if (elem.shape == Shape::Float) {
      constexpr std::array kOperators{"=", "+=", "-=", "*=", "/="};
      op = kOperators[choices_.below(kOperators.size())];
    } else {
      constexpr std::array kOperators{"=", "&=", "|=", "^=", "<<=", ">>="};
      op = kOperators[choices_.below(kOperators.size())];
    }
  }
  line(std::format("{} {} {};", to, op, value(type)));
}

void Generator::calculate_into(const std::string& to, TypeId type, std::string_view op) {
  if (choices_.below(2) != 0) {
    line(std::format("{0} = {0}.wrapping_{1}({2});", to,
                     op == "+="   ? "add"
                     : op == "-=" ? "sub"
                                  : "mul",
                     value(type)));
    return;
  }
  line(std::format("{} &= 7;", to));
  if (op == "-=")
    line(std::format("{} |= 8;", to));
  line(std::format("{} {} {} & 7;", to, op, value(type)));
}

bool Generator::has_zero(TypeId id) const {
  const Type& type = types_[id];
  if (type.shape == Shape::Enum && !type.variants[0].empty())
    return false;
  return std::ranges::all_of(type.parts, [this](TypeId part) { return has_zero(part); });
}

void Generator::jump() {
  if (loops_ == 0)
    return assign();
  note("break_continue");
  line(std::format("if {} {{ {}; }}", value(0), choices_.below(2) != 0 ? "continue" : "break"));
}

void Generator::loop() {
  if (repeats_ == 1 && cost_ < kMostSteps / 8 && choices_.chance(20))
    return long_loop();
  const std::uint32_t count = choices_.below(8);
  const std::string i = fresh("n");
  const std::string_view type = types_[int_type()].name;
  std::string head;
  switch (choices_.below(3)) {
  case 0:
    note("loop_range");
    head = std::format("for {} <- (0 as {})..{}", i, type, count);
    break;
  case 1:
    note("loop_counted");
    head = std::format("for var {0}: {1} = 0; {0} < {2}; {0} += 1", i, type, count);
    break;
  default:
    note("loop_counted");
    head = std::format("for var {0}: {1} = {2}; {0} > 0; {0} -= 1", i, type, count);
    break;
  }
  in_loop(head, i, count);
}

void Generator::long_loop() {
  note("loop_long");
  constexpr std::array<std::uint32_t, 6> kCounts{0, 1, 300, 8191, 8192, 8200};
  const std::uint32_t count = kCounts[choices_.below(kCounts.size())];
  const std::string i = fresh("n");
  // Read from a variable, so that the optimizer cannot always know it.
  const std::string end = fresh("v");
  line(std::format("var {}: i64 = {};", end, count));
  variables_.push_back({end, 1, true});
  const unsigned depth = indent_;
  // Little fits into it, which keeps the number of steps in bounds.
  indent_ = std::max(indent_, 2U);
  in_loop(choices_.below(2) != 0
              ? std::format("for {} <- 0..({} & 0x3fff)", i, end)
              : std::format("for var {0}: i64 = {1} & 0x3fff; {0} > 0; {0} -= 1", i, end),
          i, count);
  indent_ = depth;
}

void Generator::in_loop(const std::string& head, const std::string& counter, std::uint64_t count) {
  counters_.push_back(counter);
  ++loops_;
  block(head, std::max<std::uint64_t>(count, 1));
  --loops_;
  counters_.pop_back();
}

void Generator::loop_over_array() {
  const TypeId type = any_type();
  if (types_[type].shape != Shape::Array)
    return loop();
  note("loop_array");
  const std::string i = fresh("n");
  const std::string item = fresh("v");
  const std::string array = fresh("v");
  line(std::format("const {} = {};", array, value(type)));
  variables_.push_back({array, type, false});
  variables_.push_back({item, types_[type].parts[0], false});
  in_loop(std::format("for {}, {} <- {}", i, item, array), i, types_[type].width);
  variables_.pop_back();
}

void Generator::match_statement() {
  std::vector<TypeId> enums;
  for (TypeId id = scalars_; id < types_.size(); ++id) {
    if (types_[id].shape == Shape::Enum)
      enums.push_back(id);
  }
  if (enums.empty())
    return block("");
  const TypeId on = enums[choices_.below(static_cast<std::uint32_t>(enums.size()))];
  const Type type = types_[on];
  line(std::format("match {} {{", value(on)));
  ++indent_;
  for (std::size_t v = 0; v < type.variants.size(); ++v) {
    const std::size_t known = variables_.size();
    std::string names;
    for (const TypeId part : type.variants[v]) {
      const std::string name = fresh("m");
      names += (names.empty() ? "" : ", ") + name;
      variables_.push_back({name, part, false});
    }
    if (!names.empty())
      names = std::format("({})", names);
    block(std::format("{}.V{}{} =>", type.name, v, names));
    variables_.resize(known);
  }
  --indent_;
  line("}");
}

void Generator::make_function() {
  Function f{.name = fresh("f"), .params = {}, .rest = std::nullopt, .result = any_type()};
  variables_.clear();
  cost_ = 1;
  std::string params;
  bool has_default = false;
  for (std::uint32_t i = choices_.below(4); i > 0; --i) {
    has_default = has_default || choices_.chance(25);
    f.params.push_back({fresh("p"), any_type(), has_default});
    const Param& p = f.params.back();
    params += std::format("{}{}: {}", params.empty() ? "" : ", ", p.name, types_[p.type].name);
    if (has_default) {
      note("default_arg");
      params += " = " + value(p.type, kMostDepth - 1);
    }
    // The defaults after it may read it.
    variables_.push_back({p.name, p.type, false});
  }
  if (choices_.chance(25)) {
    f.rest = any_type();
    params += std::format("{}...rest: {}", params.empty() ? "" : ", ", types_[*f.rest].name);
  }
  // Where it is not inlined, the optimizer cannot know the arguments.
  if (choices_.below(2) != 0)
    line("@[noinline]");
  line(std::format("fun {}({}) -> {} {{", f.name, params, types_[f.result].name));
  ++indent_;
  if (f.rest) {
    const std::string last = fresh("v");
    line(std::format("var {}: {} = {};", last, types_[*f.rest].name, literal(*f.rest, kMostDepth)));
    line(std::format("for x <- rest {{ {} = x; }}", last));
    variables_.push_back({last, *f.rest, true});
  }
  statements();
  line(std::format("return {};", value(f.result)));
  --indent_;
  line("}");
  f.cost = cost_ + 1;
  functions_.push_back(std::move(f));
}

void Generator::make_probe() {
  const TypeId id = int_type();
  const Type& type = types_[id];
  const std::string name = fresh("e");
  variables_ = {{"x", id, false}, {"y", id, false}};
  line("@[noinline]");
  line(std::format("fun {0}(x: {1}, y: {1}) -> ({1}, bool, bool) {{ "
                   "return ({2}, {3}, {4}); }}",
                   name, type.name, calculate(id, kMostDepth - 1), compare_related(id),
                   calculate(0, kMostDepth - 1)));
  const std::vector<std::string> ends =
      type.is_signed ? std::vector<std::string>{"0", "1", "-1", least(type), most(type)}
                     : std::vector<std::string>{"0", "1", most(type)};
  for (const std::string& x : ends) {
    for (const std::string& y : ends)
      probes_ += std::format("    println(f\"{{{}({}, {})}}\");\n", name, x, y);
  }
}

std::string Generator::specifier(TypeId type) {
  const Shape shape = types_[type].shape;
  return make_specifier(choices_, shape == Shape::Int     ? Formatted::Integer
                                  : shape == Shape::Float ? Formatted::Fraction
                                                          : Formatted::Other);
}

void Generator::make_feature_mix() {
  const std::int64_t seed_val = 1 + static_cast<std::int64_t>(choices_.below(20));
  const bool early_break = choices_.below(2) != 0;
  // 1. `if var` mutates a copy without changing the original Option.
  note("if_var");
  line(std::format("{{ const opt: Option![i64] = Option.Some({}); var seen: i64 = 0; "
                   "if var Option.Some(x) = opt {{ x += 7; seen = x; }} "
                   "println(f\"ifvar {{seen}} {{opt}}\"); }}",
                   seed_val));
  // 2. Composable `then` and `finally` with `break`/`continue` and mutation inside `finally`.
  note("loop_then");
  note("loop_finally");
  line(std::format("{{ var acc: i64 = 0; var fin: i64 = 0; "
                   "for i <- 0..4 {{ acc += i; if {} and i == 2 {{ break; }} }} "
                   "then {{ acc += 100; }} finally {{ fin = acc + {}; }} "
                   "println(f\"loop {{acc}} {{fin}}\"); }}",
                   early_break ? "true" : "false", seed_val));
  // 3. Owned container fields (`String`, `Vec`, `HashMap`, `Deque`), mutating method, destructor.
  note("owned_fields_drop");
  line(std::format("{{ var bag = OwnedBag.{{ label: String(\"b\"), "
                   "items: collections.Vec![String](), "
                   "counts: collections.HashMap![String, i64](), "
                   "queue: collections.Deque![i64](), total: 0 }}; "
                   "bag.bump(\"x\", {}); bag.bump(\"y\", {}); "
                   "println(f\"bag {{bag.total}} {{bag.items.len()}} {{bag.queue.len()}}\"); }}",
                   seed_val, seed_val + 3));
  // 4. `?` operator error propagation.
  note("try_op");
  line(std::format("{{ const r1 = try_chain({}, 2); const r2 = try_chain({}, 0); "
                   "println(f\"try {{r1.is_ok()}} {{r2.is_err()}}\"); }}",
                   seed_val * 2, seed_val));
  // 5. Capturing closure spawned inside `cor` task + `select` over channels.
  note("coro_closure");
  note("select_stmt");
  line(std::format("{{ const ch = Chan![i64](cap: 2); const base: i64 = {}; "
                   "const work = fun[base](c: Chan![i64]) -> i64 {{ "
                   "c <- base + 5; return base * 2; }}; "
                   "const t = cor work(ch); "
                   "var got: i64 = 0; "
                   "select {{ const v <- ch {{ got = v; }} }} "
                   "const done = wait t; "
                   "println(f\"sel {{got}} {{done}}\"); }}",
                   seed_val));
  // 6. `region` combined with `cor` task and `Chan` (owned summary returned across boundary).
  note("region_channel");
  line(std::format("{{ const ch = Chan![String](cap: 1); "
                   "const t = cor fun(c: Chan![String]) {{ "
                   "const out = region r {{ "
                   "var v = collections.Vec![i64]@(region: r)(); "
                   "v.push({}); v.push({}); "
                   "yield f\"reg:{{v[0] + v[1]}}\"; }}; "
                   "c <- move out; }}(ch); "
                   "const msg = <- ch; wait t; println(msg); }}",
                   seed_val, seed_val + 1));
}

void Generator::make_main() {
  variables_.clear();
  cost_ = 1;
  line("fun main() {");
  ++indent_;
  for (std::uint32_t i = 1 + choices_.below(10); i > 0; --i)
    statement();
  // More than one call, or the arguments would be known in the function
  for (int call = 0; call < 4; ++call) {
    for (const Function& f : functions_) {
      if (cost_ + f.cost > kMostSteps)
        continue;
      cost_ += f.cost;
      // In a coroutine its loops ask whether to yield, and must not compute anything else for that.
      const bool as_coro = choices_.below(2) != 0;
      if (as_coro)
        note("coro_call");
      line(std::format("println(f\"{{{}{}({}){}}}\");", as_coro ? "wait cor " : "", f.name,
                       arguments(f, kMostDepth - 1), specifier(f.result)));
    }
  }
  make_feature_mix();
  body_ += oracles_;
  body_ += probes_;
  for (const Variable& v : variables_)
    line(std::format("println(f\"{{{}{}}}\");", v.name, specifier(v.type)));
  --indent_;
  line("}");
}

} // namespace slang::fuzz::detail
