/// @file
/// @brief Whole programs compiled and run in the JIT, object files, and system shims.

#include "../support/temp_dir.hpp"
#include "core_module.hpp"
#include "jit_support.hpp"

#include "tulia/codegen/ir_emitter.hpp"
#include "tulia/codegen/jit_engine.hpp"
#include "tulia/codegen/llvm_context.hpp"
#include "tulia/codegen/object_emitter.hpp"
#include "tulia/codegen/pass_pipeline.hpp"
#include "tulia/diag/diagnostic.hpp"
#include "tulia/module/tulia_mod_io.hpp"
#include "tulia/parser/parser.hpp"
#include "tulia/runtime/runtime_abi.h"
#include "tulia/source/source_buffer.hpp"

#include <catch2/catch_test_macros.hpp>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace tulia::codegen;
using namespace tulia::diag;
using namespace tulia::module;
using namespace tulia::parser;
using namespace tulia::source;

namespace {

std::atomic<int> g_stale_traps{0};

void test_trap_cb(const char* /*code*/, const char* /*msg*/) {
  g_stale_traps.fetch_add(1, std::memory_order_relaxed);
}

} // namespace

TEST_CASE("E2E JIT executes i24/i64 math, **, if-yield, for <-, then/finally, structs, enums, and "
          "generics",
          "[codegen][jit][e2e]") {
  const std::string src = R"(
struct Vec2 {
    x: i64;
    y: i64;
    fun norm_sq(self: *Self) -> i64 {
        return self.x * self.x + self.y * self.y;
    }
}

enum ResultTag {
    Ok(i64),
    Err(i64),
}

fun double_val![T: Numeric](x: T) -> T {
    return x + x;
}

fun main() -> i64 {
    const v = Vec2.{ x: 3, y: 4 };
    var total = v.norm_sq(); // 25
    const arr = [1, 2, 3, 4];
    for item <- arr {
        total += item;
    } then {
        total += 10; // runs on normal exit -> 25 + 10 + 10 = 45
    } finally {
        total += 5;  // always runs -> 50
    }

    const picked = if total == 50 { yield 2 ** 3 ** 2; } else { yield 0; }; // 512
    const small: i24 = 100;
    const tag = ResultTag.Ok(7);
    const m = match tag {
        ResultTag.Ok(n) => n,
        ResultTag.Err(e) => -e,
    };
    return total + picked + (small as i64) + double_val![i64](m); // 50 + 512 + 100 + 14 = 676
}
)";
  auto res = jit_run_i64(src, OptLevel::O2);
  REQUIRE(res.has_value());
  CHECK(*res == 676);
}

TEST_CASE("E2E JIT executes f-strings with :x, :z base-62, alignment, and runtime bigint",
          "[codegen][jit][fstring][bigint]") {
  const std::string src = R"(
fun main() -> String {
    const x: i64 = 255;
    const big: bigint = 100000000000000000000 + 23;
    const b62: i64 = 62;
    return f"hex={x:x}, b62={b62:z}, big={big}, ch={'A'}";
}
)";
  auto res = jit_run_str(src);
  REQUIRE(res.has_value());
  CHECK(*res == "hex=ff, b62=10, big=100000000000000000023, ch=A");
}

TEST_CASE("E2E JIT executes Region blocks, coroutines (cor/wait), and runtime Region/Channel/Trap "
          "invariants",
          "[codegen][jit][regions][coro][timing]") {
  // 1. JIT-executed `region` + `cor` + `wait`
  const std::string src = R"(
fun compute(a: i64, b: i64) -> i64 {
    return region work(cap: 2048) {
        yield a * b + 1;
    };
}

fun main() -> i64 {
    const t1 = cor compute(6, 7);
    const t2 = cor compute(8, 9);
    return (wait t1) + (wait t2); // 43 + 73 = 116
}
)";
  auto res = jit_run_i64(src, OptLevel::O1);
  REQUIRE(res.has_value());
  CHECK(*res == 116);

  // 2. Region free lists, reset for reuse, and the generation check trap.
  TuliaRegion* region = tulia_rt_region_with_cap(512);
  const uint64_t first_gen = tulia_rt_region_gen(region);
  void* a = tulia_rt_region_alloc(region, 40, 8);
  REQUIRE(a != nullptr);
  tulia_rt_region_free(region, a, 40);
  CHECK(tulia_rt_region_alloc(region, 33, 8) == a); // same 64-byte class
  CHECK(tulia_rt_region_alloc(region, 33, 8) != a);
  for (int i = 0; i < 200; ++i) // spills into more slabs
    REQUIRE(tulia_rt_region_alloc(region, 1000, 16) != nullptr);
  void* large = tulia_rt_region_alloc(region, 5000, 16);
  REQUIRE(large != nullptr);
  tulia_rt_region_free(region, large, 5000); // too large to list: ignored

  tulia_rt_region_reset(region);
  CHECK(tulia_rt_region_gen(region) == first_gen + 1);
  g_stale_traps.store(0);
  tulia_rt_set_trap_handler(&test_trap_cb);
  tulia_rt_check_gen(region, first_gen); // left over from before the reset
  tulia_rt_set_trap_handler(nullptr);
  CHECK(g_stale_traps.load() == 1);
  // The memory is reused: the first block after a reset is the start of the largest slab, and
  // refilling it takes no new slabs.
  void* again = tulia_rt_region_alloc(region, 16, 16);
  REQUIRE(again != nullptr);
  for (int i = 0; i < 200; ++i)
    REQUIRE(tulia_rt_region_alloc(region, 1000, 16) != nullptr);
  tulia_rt_region_drop(region); // reclaims every slab (0 ASan leaks)

  // 3. A closed channel gives what it still holds, then nothing.
  TuliaChan* ch = tulia_rt_chan_new(4, sizeof(int64_t), alignof(int64_t), nullptr);
  for (int64_t value : {10, 20})
    tulia_rt_chan_send(ch, &value);
  tulia_rt_chan_close(ch);
  int64_t got = 0;
  CHECK(tulia_rt_chan_recv(ch, &got) == 1);
  CHECK(got == 10);
  CHECK(tulia_rt_chan_recv(ch, &got) == 1);
  CHECK(got == 20);
  CHECK(tulia_rt_chan_recv(ch, &got) == 0);
  tulia_rt_chan_drop(ch);
}

TEST_CASE("Traps that no program can cause yet", "[codegen][runtime]") {
  static std::string seen;
  tulia_rt_set_trap_handler(
      [](const char* code, const char*) { seen.append(code).push_back(' '); });

  tulia_rt_bigint_drop(tulia_rt_bigint_from_str("1x"));
  CHECK(seen == "RT0000 ");

  seen.clear();
  TuliaChan* ch = tulia_rt_chan_new(1, sizeof(int64_t), alignof(int64_t), nullptr);
  tulia_rt_chan_close(ch);
  int64_t value = 1;
  tulia_rt_chan_send(ch, &value);
  CHECK(seen == "RT0007 ");
  tulia_rt_chan_drop(ch);
  tulia_rt_set_trap_handler(nullptr);
}

TEST_CASE("AOT object emission (.o) and .tulia.mod binary interface cache round-trip cleanly",
          "[codegen][aot][tulia_mod]") {
  const std::string src = R"(
pub struct Pair {
    a: i64;
    b: i64;
}

pub fun sum_pair(p: Pair) -> i64 {
    return p.a + p.b;
}
)";
  SourceBuffer buf("mod_test.tul", src);
  DiagnosticEngine diag;
  Parser p(buf, diag);
  auto parsed = p.parse_program();
  REQUIRE_FALSE(diag.has_errors());

  auto hir_mod = analyze_with_core("demo.math", parsed.program, diag);
  REQUIRE_FALSE(diag.has_errors());

  // Emit `.tulia.mod` binary cache and round-trip verify.
  const auto tmp_dir = std::filesystem::temp_directory_path();
  const auto tulia_mod_path = tmp_dir / "tulia_test_demo_math.tulia.mod";
  const auto obj_path = tmp_dir / "tulia_test_demo_math.o";

  const auto hash = compute_source_hash(src);
  const auto art = extract_tulia_mod(hir_mod, hash);
  REQUIRE(write_tulia_mod_file(art, tulia_mod_path).has_value());

  auto loaded = read_tulia_mod_file(tulia_mod_path);
  REQUIRE(loaded.has_value());
  CHECK(loaded->format_version == kTuliaModFormatVersion);
  CHECK(loaded->module_name == "demo.math");
  CHECK(loaded->source_hash == hash);
  REQUIRE(loaded->structs.size() == 1);
  CHECK(loaded->structs[0].name == "Pair");
  REQUIRE(loaded->functions.size() == 1);
  CHECK(loaded->functions[0].name == "sum_pair");

  // Verify `.tulia.mod` summary round-trips has_loop/hides_region/hides_one_coroutine and rejects
  // v1.
  TuliaModArtifact v2;
  v2.module_name = "std/demo";
  v2.source_hash = 42;
  v2.functions.push_back(TuliaModFunction{
      .name = "std/demo.make",
      .ret_type = "String",
      .allocates = true,
      .is_suspending = true,
      .waits = true,
      .has_loop = true,
      .hides_region = true,
      .hides_one_coroutine = true,
      .hides_destructor = true,
      .no_capture_params = 0b101ULL,
  });
  const auto v2_path = tmp_dir / "tulia_test_v2.tulia.mod";
  REQUIRE(write_tulia_mod_file(v2, v2_path).has_value());
  auto loaded_v2 = read_tulia_mod_file(v2_path);
  REQUIRE(loaded_v2.has_value());
  REQUIRE(loaded_v2->functions.size() == 1);
  CHECK(loaded_v2->functions[0].allocates);
  CHECK(loaded_v2->functions[0].is_suspending);
  CHECK(loaded_v2->functions[0].waits);
  CHECK(loaded_v2->functions[0].has_loop);
  CHECK(loaded_v2->functions[0].hides_region);
  CHECK(loaded_v2->functions[0].hides_one_coroutine);
  CHECK(loaded_v2->functions[0].hides_destructor);
  CHECK(loaded_v2->functions[0].no_capture_params == 0b101ULL);

  TuliaModArtifact v_bad = v2;
  v_bad.format_version = 6;
  const auto v_bad_path = tmp_dir / "tulia_test_v_bad.tulia.mod";
  REQUIRE(write_tulia_mod_file(v_bad, v_bad_path).has_value());
  const auto bad_ver = read_tulia_mod_file(v_bad_path);
  REQUIRE_FALSE(bad_ver.has_value());
  CHECK(bad_ver.error().contains("unsupported .tulia.mod version 6"));

  // Legacy pre-0.1 magic with formats 1 through 6 reports an explicit old-format rebuild error.
  for (std::uint32_t old_ver = 1; old_ver <= 6; ++old_ver) {
    const auto old_path = tmp_dir / ("tulia_test_old_v" + std::to_string(old_ver) + ".tulia.mod");
    std::ofstream out(old_path, std::ios::binary | std::ios::trunc);
    const char old_magic[8] = {'T', 'U', 'L', 'I', 'A', '\0', '\1', '\0'};
    out.write(old_magic, sizeof(old_magic));
    out.write(reinterpret_cast<const char*>(&old_ver), sizeof(old_ver));
    out.close();
    const auto old_res = read_tulia_mod_file(old_path);
    REQUIRE_FALSE(old_res.has_value());
    CHECK(old_res.error().contains("old .tulia.mod format"));
    CHECK(old_res.error().contains("rebuilding"));
    std::filesystem::remove(old_path);
  }

  // Truncated file with legacy magic still reports old format.
  {
    const auto old_trunc = tmp_dir / "tulia_test_old_trunc.tulia.mod";
    std::ofstream out(old_trunc, std::ios::binary | std::ios::trunc);
    const char old_magic[8] = {'T', 'U', 'L', 'I', 'A', '\0', '\1', '\0'};
    out.write(old_magic, sizeof(old_magic));
    out.close();
    const auto old_res = read_tulia_mod_file(old_trunc);
    REQUIRE_FALSE(old_res.has_value());
    CHECK(old_res.error().contains("old .tulia.mod format"));
    CHECK(old_res.error().contains("rebuilding"));
    std::filesystem::remove(old_trunc);
  }

  // A damaged file that promises billions of functions is refused, without memory for them.
  std::fstream damaged(v2_path, std::ios::in | std::ios::out | std::ios::binary);
  const std::string name = "std/demo.make";
  const std::string bytes((std::istreambuf_iterator<char>(damaged)), {});
  const std::size_t name_at = bytes.find(name);
  REQUIRE(name_at != std::string::npos);
  // The number of functions stands before the length of the first name.
  damaged.clear();
  damaged.seekp(static_cast<std::streamoff>(name_at - (2 * sizeof(std::uint32_t))));
  damaged.write("\xFF\xFF\xFF\xFF", 4);
  damaged.close();
  CHECK_FALSE(read_tulia_mod_file(v2_path).has_value());

  std::filesystem::remove(v2_path);
  std::filesystem::remove(v_bad_path);

  // Emit native `.o` object file via LLVM 21 TargetMachine.
  LlvmBackendContext backend;
  auto llvm_mod = emit_llvm_ir(backend, hir_mod);
  REQUIRE(llvm_mod.has_value());
  REQUIRE(emit_object_file(**llvm_mod, obj_path, OptLevel::O2).has_value());
  CHECK(std::filesystem::exists(obj_path));
  CHECK(std::filesystem::file_size(obj_path) > 0);

  std::error_code ec;
  std::filesystem::remove(tulia_mod_path, ec);
  std::filesystem::remove(obj_path, ec);
}

TEST_CASE("A program is translated without what its entry does not lead to", "[codegen]") {
  SourceBuffer buf("used.tul", R"(
struct Held { n: i64; fun drop(self: *mut Self) { ended(); } }
fun ended() {}
fun pointed(x: i64) -> i64 { return x; }
fun used() -> i64 { const h = Held.{ n: 1 }; const f = pointed; return f(h.n); }
fun unused() -> i64 { return only_there(); }
fun only_there() -> i64 { return 2; }
fun itself(n: i64) -> i64 { return itself(n); }
fun main() { _ = used(); }
)");
  DiagnosticEngine diag;
  const auto parsed = Parser(buf, diag).parse_program();
  const auto hir = analyze_with_core("", parsed.program, diag);
  REQUIRE_FALSE(diag.has_errors());
  const auto has = [&](const EmitOptions& options, std::string_view name) {
    LlvmBackendContext backend;
    const auto mod = emit_llvm_ir(backend, hir, options);
    REQUIRE(mod.has_value());
    return (*mod)->getFunction(name) != nullptr;
  };
  const EmitOptions program{.emit_entry_shim = true};
  for (const auto* name : {"_.used", "_.pointed", "Held.drop", "_.ended"})
    CHECK(has(program, name));
  for (const auto* name : {"_.unused", "_.only_there", "_.itself"}) {
    CHECK_FALSE(has(program, name));
    // An object file may be used by others.
    CHECK(has(EmitOptions{}, name));
  }
}

TEST_CASE("Synthesized Repr emits valid re-parseable Tulia code and custom Display/Repr works",
          "[codegen][repr][fmt]") {
  const std::string src = R"(
        struct Point {
            x: i64;
            y: i64;
        }
        enum Color {
            Red,
            Rgb(i64, i64, i64),
        }
        struct Boxed {
            pt: Point;
            col: Color;
            label: str;
            ch: char;
        }
        fun main() -> String {
            const b = Boxed.{
                pt: Point.{ x: 10, y: 20 },
                col: Color.Rgb(1, 2, 3),
                label: "hi\n\"sl\"",
                ch: '\n',
            };
            return f"{b:r}";
        }
    )";

  auto repr_res = jit_run_str(src);
  REQUIRE(repr_res.has_value());
  CHECK(
      *repr_res ==
      R"(Boxed.{ pt: Point.{ x: 10, y: 20 }, col: Color.Rgb(1, 2, 3), label: "hi\n\"sl\"", ch: '\n' })");

  // Re-parse the synthesized Repr output as a valid Tulia expression.
  const std::string reparse_src =
      std::format("fun main() -> i64 {{ const x = {}; return 0; }}", *repr_res);
  SourceBuffer rbuf("repr_roundtrip.tul", reparse_src);
  DiagnosticEngine rdiag;
  Parser rp(rbuf, rdiag);
  auto rparsed = rp.parse_program();
  CHECK_FALSE(rdiag.has_errors());
}

TEST_CASE("Custom fmt/repr, print/eprintln/dbg, and region-scoped f-strings run leak-free",
          "[codegen][fmt][dbg]") {
  const std::string custom_src = R"TULIA(
        struct Pair {
            a: i64;
            b: i64;

            fun fmt(self: *Self, buf: *mut FmtBuf) {
                buf.write_str(f"({self.a}, {self.b})" as str);
            }

            fun repr(self: *Self, buf: *mut FmtBuf) {
                buf.write_str(f"Pair.{{ a: {self.a}, b: {self.b} }}" as str);
            }
        }
        fun main() -> String {
            const p = Pair.{ a: 3, b: 4 };
            return f"{p}|{p:r}";
        }
    )TULIA";

  auto custom_res = jit_run_str(custom_src);
  REQUIRE(custom_res.has_value());
  CHECK(*custom_res == "(3, 4)|Pair.{ a: 3, b: 4 }");

  const std::string dbg_src = R"(
        fun main() -> i64 {
            const v = dbg(20 + 22);
            region r(cap: 4096) {
                const s = f"val={v} hex={v:x}";
                println(s);
                eprintln(f"err_check={v}");
            }
            return v;
        }
    )";
  auto dbg_res = jit_run_i64(dbg_src);
  REQUIRE(dbg_res.has_value());
  CHECK(*dbg_res == 42);
}

TEST_CASE("Constructors, default params, safe zero-init, sized regions, tuples, @[...], and extern "
          "C work E2E",
          "[codegen][constructors][tuples][directives]") {
  const std::string src = R"TULIA(
        extern "C" fun labs(value: i64) -> i64;

        struct Counter {
            val: i64;

            fun new(init_val: i64 = 10) -> Self {
                return Counter.{ val: init_val };
            }
        }

        struct Box![T] {
            item: T;
            tag: i64;

            fun new(item: T, tag: i64 = 7) -> Self {
                return Box![T].{ item: item, tag: tag };
            }
        }

        @[inline]
        fun divmod(a: i64, b: i64) -> (i64, i64) {
            return (a / b, a % b);
        }

        @[noinline]
        @[unsafe]
        fun compute_in_region(n: i64) -> i64 {
            const x = region r(cap: 4096) {
                var a: i64;
                var c: Counter;
                const b = Box![i64](5);
                const c2 = Counter(init_val: 20);
                yield a + c.val + b.item + b.tag + c2.val;
            };
            const y = region scratch(cap: n * 1024) {
                const (q, r) = divmod(17, 5);
                const tup = (q, r);
                yield tup.0 * 10 + tup.1;
            };
            const p = labs(-16);
            return x + y + p;
        }

        fun main() -> i64 {
            return compute_in_region(4);
        }
    )TULIA";

  // x = 0 + 10 + 5 + 7 + 20 = 42
  // y = 3 * 10 + 2 = 32
  // p = |-16| = 16
  // total = 90
  auto res = jit_run_i64(src);
  REQUIRE(res.has_value());
  CHECK(*res == 90);

  const std::string tuple_repr_src = R"TULIA(
        fun main() -> String {
            const t = (3, "ok");
            return f"{t:r}";
        }
    )TULIA";
  auto trepr = jit_run_str(tuple_repr_src);
  REQUIRE(trepr.has_value());
  CHECK(*trepr == R"((3, "ok"))");
}

TEST_CASE("First-class functions, closures, nested capturing fun, ?, slices, bigrat/bigfloat, and "
          "anon structs work E2E",
          "[codegen][closures][try][slices][bignum]") {
  const std::string clo_src = R"TULIA(
        fun double_it(x: i64) -> i64 { return x * 2; }
        fun apply(f: fun(i64) -> i64, x: i64) -> i64 { return f(x); }

        fun main() -> i64 {
            const k: i64 = 10;
            fun add_k[k](x: i64) -> i64 { return x + k; }
            const mul3 = fun(x: i64) -> i64 { return x * 3; };
            const sub_k = fun[k](x: i64) -> i64 { return x - k; };
            return apply(double_it, 5) + apply(add_k, 4) + apply(mul3, 6) + apply(sub_k, 25);
        }
    )TULIA";
  // 10 + 14 + 18 + 15 = 57
  auto clo_res = jit_run_i64(clo_src);
  REQUIRE(clo_res.has_value());
  CHECK(*clo_res == 57);

  const std::string try_slice_anon_src = R"TULIA(
        fun step(ok: bool, v: i64) -> Result![i64, i64] {
            if ok { return Result.Ok(v); }
            return Result.Err(-99);
        }

        fun run_try(fail: bool) -> Result![i64, i64] {
            const a = step(true, 10)?;
            const b = step(not fail, 32)?;
            return Result.Ok(a + b);
        }

        fun main() -> String {
            const r_ok = match run_try(false) {
                Result.Ok(v) => v,
                Result.Err(e) => e,
            };
            const r_err = match run_try(true) {
                Result.Ok(v) => v,
                Result.Err(e) => e,
            };
            const s = "abcdef";
            const sub = s[1..4];
            const bytes = sub as []u8;
            const arr = [10, 20, 30, 40];
            const sl = arr[1..3];
            const rec = .{ id: r_ok, err: r_err, sub: sub, blen: bytes.len(), sl0: sl[0], sl_len: sl.len() };
            return f"{rec.id}:{rec.err}:{rec.sub}:{rec.blen}:{rec.sl0}:{rec.sl_len}";
        }
    )TULIA";
  auto tsa_res = jit_run_str(try_slice_anon_src);
  REQUIRE(tsa_res.has_value());
  CHECK(*tsa_res == "42:-99:bcd:3:20:2");

  const std::string bignum_src = R"TULIA(
        fun main() -> String {
            const r1 = bigrat.from_i64(1, 3);
            const r2 = bigrat.from_i64(1, 6);
            const rsum = r1 + r2;
            const bf = bigfloat.from_i64(2, 128).sqrt();
            return f"{rsum}|{bf:.6}";
        }
    )TULIA";
  auto bn_res = jit_run_str(bignum_src);
  REQUIRE(bn_res.has_value());
  CHECK(bn_res->starts_with("1/2|1.41421"));
}

TEST_CASE("Any, Union, type patterns, if const, select, and atomic intrinsics work E2E",
          "[codegen][jit][e2e][chunk5]") {
  const std::string any_union_src = R"TULIA(
        enum Val {
            Num(i64),
            Text(str),
        }

        fun main() -> i64 {
            const a: Any = 42;
            const m_a = match a {
                x: i64 => x,
                s: str => 0,
                _ => -1,
            };
            const u: Union![i64, str] = "hi";
            const m_u = if const s: str = u {
                yield s.len() as i64;
            } else {
                yield 0;
            };
            const ev = Val.Num(77);
            const m_e = if const n: Val.Num = ev {
                yield n;
            } else {
                yield 0;
            };
            return m_a + m_u + m_e;
        }
    )TULIA";
  auto au_res = jit_run_i64(any_union_src);
  REQUIRE(au_res.has_value());
  CHECK(*au_res == 42 + 2 + 77);

  const std::string select_atomic_src = R"TULIA(
        @[intrinsic("atomic_load")]
        fun atomic_load(p: *i64) -> i64;
        @[intrinsic("atomic_add")]
        fun atomic_add(p: *mut i64, v: i64) -> i64;
        @[intrinsic("atomic_compare_exchange")]
        fun atomic_cas(p: *mut i64, expected: i64, desired: i64) -> bool;

        @[unsafe]
        fun main() -> i64 {
            var counter: i64 = 10;
            const prev = atomic_add(counter.&mut, 5);
            const cas_ok = atomic_cas(counter.&mut, 15, 20);
            const cur = atomic_load(counter.&);

            const ch1 = Chan![i64](cap: 4);
            const ch2 = Chan![i64](cap: 4);
            ch1 <- 100;
            var sel_val: i64 = 0;
            select {
                const v <- ch1 {
                    sel_val = v;
                }
                ch2 <- 9 {
                    sel_val = 9;
                }
                _ {
                    sel_val = -1;
                }
            }
            var def_val: i64 = 0;
            select {
                const v <- ch1 {
                    def_val = v;
                }
                _ {
                    def_val = 3;
                }
            }
            return prev + cur + sel_val + def_val + (if cas_ok { yield 1; } else { yield 0; });
        }
    )TULIA";
  auto sa_res = jit_run_i64(select_atomic_src);
  if (!sa_res)
    FAIL(sa_res.error());
  // prev(10) + cur(20) + sel_val(100) + def_val(3) + cas_ok(1) = 134
  CHECK(*sa_res == 134);
}

TEST_CASE("OS syscall shims, epoll netpoller, and sync primitives work cleanly",
          "[runtime][os][epoll][sync][timing]") {
  namespace fs = std::filesystem;
  const fs::path tmp = tulia::test_support::unique_temp_dir("tulia_rt_os_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp, ec);

  // 1. rt_os: open/write/pread/ftruncate/chmod/stat/rename/unlink + getcwd/getrandom/clock_ns
  const std::string p1 = (tmp / "a.txt").string();
  const std::string p2 = (tmp / "b.txt").string();
  const int32_t fd =
      tulia_rt_os_open(p1.data(), static_cast<int64_t>(p1.size()), 1 | 2 | 4 | 8, 0644);
  REQUIRE(fd >= 0);
  const char* msg = "hello world";
  CHECK(tulia_rt_os_write(fd, reinterpret_cast<const uint8_t*>(msg), 11) == 11);
  CHECK(tulia_rt_os_ftruncate(fd, 5) == 0);
  uint8_t rbuf[16] = {};
  CHECK(tulia_rt_os_pread(fd, rbuf, 16, 0) == 5);
  CHECK(std::memcmp(rbuf, "hello", 5) == 0);
  CHECK(tulia_rt_os_fchmod(fd, 0600) == 0);
  int64_t st_sz = 0;
  uint32_t st_mode = 0;
  int32_t st_kind = -1;
  int64_t st_mtime = 0;
  CHECK(tulia_rt_os_fsync(fd) == 0);
  CHECK(tulia_rt_os_fstat(fd, &st_sz, &st_mode, &st_kind, &st_mtime) == 0);
  CHECK(st_sz == 5);
  CHECK((st_mode & 0777U) == 0600U);
  CHECK(st_kind == 2);
  CHECK(st_mtime > 0);
  // A NUL byte must not cut the path short and reach another file.
  const std::string nul_path = p1 + std::string("\0x", 2);
  CHECK(tulia_rt_os_unlink(nul_path.data(), static_cast<int64_t>(nul_path.size())) == -EINVAL);
  CHECK(tulia_rt_os_close(fd) == 0);

  CHECK(tulia_rt_os_rename(p1.data(), static_cast<int64_t>(p1.size()), p2.data(),
                           static_cast<int64_t>(p2.size())) == 0);
  CHECK(tulia_rt_os_unlink(p2.data(), static_cast<int64_t>(p2.size())) == 0);

  uint8_t cwd_buf[512] = {};
  CHECK(tulia_rt_os_getcwd(cwd_buf, sizeof(cwd_buf)) > 0);
  uint8_t rnd[16] = {};
  CHECK(tulia_rt_os_getrandom(rnd, 16) == 16);
  CHECK(tulia_rt_os_clock_ns() > 0);

  // 2. rt_net and rt_io: TuliaSockAddr layout + loopback UDP, tried and waited for
  STATIC_CHECK(sizeof(TuliaSockAddr) == 24);
  STATIC_CHECK(offsetof(TuliaSockAddr, family) == 0);
  STATIC_CHECK(offsetof(TuliaSockAddr, reserved) == 1);
  STATIC_CHECK(offsetof(TuliaSockAddr, port) == 2);
  STATIC_CHECK(offsetof(TuliaSockAddr, scope_id) == 4);
  STATIC_CHECK(offsetof(TuliaSockAddr, addr) == 8);

  TuliaSockAddr lo{};
  lo.family = 4;
  lo.port = 0;
  lo.addr[0] = 127;
  lo.addr[3] = 1;
  TuliaIo* server = nullptr;
  TuliaIo* client = nullptr;
  REQUIRE(tulia_rt_net_udp_bind(&lo, &server) == 0);
  REQUIRE(tulia_rt_net_udp_bind(&lo, &client) == 0);
  TuliaSockAddr bound{};
  REQUIRE(tulia_rt_net_local_addr(server, &bound) == 0);
  REQUIRE(bound.family == 4);
  REQUIRE(bound.port > 0);

  uint8_t ubuf[16] = {};
  uint32_t seen = 0;
  int32_t trunc = 0;
  TuliaSockAddr peer{};
  CHECK(tulia_rt_net_udp_try_recv_from(server, ubuf, sizeof(ubuf), &peer, &trunc, &seen) ==
        TULIA_IO_NOT_NOW);
  const char* ping = "ping";
  uint32_t send_seen = 0;
  CHECK(tulia_rt_net_udp_try_send_to(client, reinterpret_cast<const uint8_t*>(ping), 4, &bound,
                                     &send_seen) == 4);
  tulia_rt_io_wait(server, TULIA_IO_READ, seen);
  CHECK(tulia_rt_net_udp_try_recv_from(server, ubuf, sizeof(ubuf), &peer, &trunc, &seen) == 4);
  CHECK(trunc == 0);
  CHECK(std::memcmp(ubuf, "ping", 4) == 0);
  tulia_rt_io_close(client);
  tulia_rt_io_close(server);

  // 3. rt_sync: Mutex, Semaphore, WaitGroup across threads
  TuliaMutex* mu = tulia_rt_mutex_new();
  TuliaSemaphore* sem = tulia_rt_sem_new(2);
  TuliaWaitGroup* wg = tulia_rt_wg_new();
  int64_t shared_sum = 0;
  tulia_rt_wg_add(wg, 4);
  std::vector<std::thread> threads;
  threads.reserve(4);
  for (int i = 0; i < 4; ++i) {
    threads.emplace_back([&]() {
      for (int64_t waits_since = tulia_rt_sem_acquire(sem, 0); waits_since != 0;)
        waits_since = tulia_rt_sem_acquire(sem, waits_since);
      for (int64_t waits_since = tulia_rt_mutex_lock(mu, 0); waits_since != 0;)
        waits_since = tulia_rt_mutex_lock(mu, waits_since);
      shared_sum += 10;
      tulia_rt_mutex_unlock(mu);
      tulia_rt_sem_release(sem);
      tulia_rt_wg_done(wg);
    });
  }
  tulia_rt_wg_wait(wg);
  for (auto& t : threads)
    t.join();
  CHECK(shared_sum == 40);
  tulia_rt_wg_drop(wg);
  tulia_rt_sem_drop(sem);
  tulia_rt_mutex_drop(mu);

  fs::remove_all(tmp, ec);
}

TEST_CASE("raise_open_file_limit raises up to hard limit and is inherited", "[runtime][os]") {
  // Run inside a forked child so we never lower or alter the test runner's own RLIMIT_NOFILE.
  const pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    struct rlimit rl{};
    if (::getrlimit(RLIMIT_NOFILE, &rl) != 0)
      ::_exit(1);
    const rlim_t cap_hard = rl.rlim_max < 256 ? rl.rlim_max : 256;
    const rlim_t cap_soft = cap_hard > 128 ? 128 : cap_hard / 2;
    rl.rlim_cur = cap_soft;
    rl.rlim_max = cap_hard;
    if (::setrlimit(RLIMIT_NOFILE, &rl) != 0)
      ::_exit(2);

    // 1. Without calling raise_open_file_limit, soft limit stays as set.
    struct rlimit check_rl{};
    if (::getrlimit(RLIMIT_NOFILE, &check_rl) != 0 || check_rl.rlim_cur != cap_soft)
      ::_exit(3);

    // 2. Requesting below current soft limit succeeds and never lowers it.
    uint64_t out = 0;
    if (tulia_rt_os_raise_open_file_limit(16, &out) != 0 || out != cap_soft)
      ::_exit(4);

    // 3. Requesting above hard limit fails with -EPERM.
    if (tulia_rt_os_raise_open_file_limit(static_cast<uint64_t>(cap_hard) + 1, &out) != -EPERM)
      ::_exit(5);

    // 4. Raising to a specific target between soft and hard succeeds.
    const uint64_t mid =
        static_cast<uint64_t>(cap_soft) + (static_cast<uint64_t>(cap_hard - cap_soft) / 2U);
    if (tulia_rt_os_raise_open_file_limit(mid, &out) != 0 || out != mid)
      ::_exit(6);

    // 5. Passing 0 raises to the hard limit.
    if (tulia_rt_os_raise_open_file_limit(0, &out) != 0 || out != cap_hard)
      ::_exit(7);

    // 6. A grandchild inherits the raised limit.
    const pid_t gpid = ::fork();
    if (gpid < 0)
      ::_exit(8);
    if (gpid == 0) {
      struct rlimit grl{};
      if (::getrlimit(RLIMIT_NOFILE, &grl) != 0 || grl.rlim_cur != cap_hard)
        ::_exit(9);
      ::_exit(0);
    }
    int gstatus = 0;
    if (::waitpid(gpid, &gstatus, 0) < 0 || !WIFEXITED(gstatus) || WEXITSTATUS(gstatus) != 0)
      ::_exit(10);
    ::_exit(0);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  REQUIRE(WIFEXITED(status));
  CHECK(WEXITSTATUS(status) == 0);
}
