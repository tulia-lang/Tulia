/// @file
/// @brief How a trace spells names and frames, whatever a frame's code knows of itself.

#include "rt_trace.hpp"
#include "trace/symbol_names.hpp"

#include <catch2/catch_test_macros.hpp>

using tulia::rt::format_frame;
using tulia::rt::source_name;
using tulia::rt::TraceFrame;

TEST_CASE("Symbols are shown as the source spells them", "[runtime][trace]") {
  CHECK(source_name("_.area") == "area");
  CHECK(source_name("__tulia_main") == "main");
  CHECK(source_name("std/core.String.len") == "std/core.String.len");
  CHECK(source_name("#acme.area") == "acme.area");
  CHECK(source_name("$at$self/shapes.area") == "@self/shapes.area");
  CHECK(source_name("$at$coro/my-http.get") == "@coro/my-http.get");
  CHECK(source_name("$at$coro/my-http.get$coro.resume") == "@coro/my-http.get");
  CHECK(source_name("Pair!i64!str.fmt") == "Pair![i64, str].fmt");
  CHECK(source_name("std/core.Option!_28usize_2c_20char_29.take") ==
        "std/core.Option![(usize, char)].take");
  CHECK(source_name("Box!std_2fcore_2eString") == "Box![std/core.String]");
  // A name of the program that holds `_` stays as it is.
  CHECK(source_name("_.read_all") == "read_all");
}

TEST_CASE("Each frame shows what is known of it", "[runtime][trace]") {
  // Code built with --trace=lines, with --trace=names, and code without a symbol (written in C, or
  // built with --trace=none) side by side.
  CHECK(format_frame(TraceFrame{.address = 0x10, .name = "_.f", .file = "main.tul", .line = 3}) ==
        "  at f (main.tul:3)\n");
  CHECK(format_frame(TraceFrame{.address = 0x20, .name = "_.g", .file = "", .line = 0}) ==
        "  at g\n");
  CHECK(format_frame(TraceFrame{.address = 0x30, .name = "", .file = "", .line = 0}) ==
        "  at 0x30 (no name)\n");
}
