# Tulia

**Simple to write. Fast to run.**

*Tulia* is Swahili for "relax, settle down", and that is how programming in it should feel. It is a compiled, statically typed language for everything from a ten-line script to a production application. You write straightforward code, and the compiler catches most mistakes before your program runs.

- **Easy to start.** `tulia run hello.tul` compiles and runs a file in one step. Types are inferred for local variables, and the same tool builds, checks and tests your code.
- **Memory-safe, without a garbage collector.** Every value has one owner and is cleaned up when that owner goes out of scope. The compiler checks that nothing is used after it is gone.
- **Regions for short-lived data.** Put many values in one `region` block and release their memory together when it ends.
- **Concurrency without a second kind of function.** Put `cor` before a call to run it alongside the rest of your program, and `wait` for its result. The compiler rejects code where two tasks could change the same value at once.
- **No nulls, no exceptions.** Missing values and errors are ordinary values, and the compiler won't let you ignore an error.
- **Your own types, from the start.** Structs, enums, interfaces and generics work together, with no inheritance to untangle.
- **Numbers that fit the problem.** Use integers from 1 to 512 bits wide, or `bigint` when there should be no limit.

Tulia is under active development, so expect rough edges and changes to the language.

## Prerequisites

- CMake 3.27+ (or `mise install` via [mise.toml](mise.toml) for portable CLI tools `cmake`, `ninja`, `python`, `clang-format`, and `clang-tidy`)
- C++23 compiler (Clang 21+ or GCC 15+) and LLVM 21 (`llvm-config-21` / `LLVMConfig.cmake` with `libLLVM`) via your OS package manager
- Doxygen (`doxygen Doxyfile`) for generating API documentation
- Network access on first configure if Catch2 v3.8.0 is fetched via CMake `FetchContent`

## Repository Layout

```text
├── cmake/                  # C++23 / sanitizer options & LLVM 21 / Catch2 setup
├── docs/                   # Language specification, memory and coroutine design, grammar
│   ├── guide/              # Teaches the language from the beginning
│   └── errors/             # What each error means, what causes it, and how to fix it
├── include/tulia/          # Public C++23 headers (support, diag, source, bigint, lexer, driver, codegen)
├── lib/                    # Modular C++23 library implementations
├── tools/tulia/            # compiler CLI binary entry point
├── benchmarks/kernels/     # Small programs in Tulia, Go, Rust and Python, to compare speed
├── scripts/                # Standalone helper & encoding scripts
└── tests/                  # Tests of the compiler's parts (Catch2) and micro-benchmarks
    └── lang/               # Programs that say in comments what must happen
```

## Install

With the prerequisites above, and `clang++` or `g++` to link programs:

```bash
CXX=clang++-21 cmake --preset release -DTULIA_ENABLE_TESTING=OFF
cmake --build --preset release
cmake --install release --component tulia --prefix ~/.local
```

This makes `~/.local/bin/tulia` and `~/.local/lib/tulia`, which holds the standard library and the runtime. `tulia` finds them from where it is, so both can be moved together. It still needs the shared library of LLVM 21. When `~/.local/bin` is in your `PATH`, try it:

```bash
echo 'fun main() { println("Hello!"); }' > hello.tul
tulia run hello.tul
```

To remove it, delete `~/.local/bin/tulia` and `~/.local/lib/tulia`.

## Building, Testing & Benchmarking

```bash
mise install          # cmake, ninja, python, and the programs that check the code
mise run doctor       # names the system packages that are missing
mise run build        # debug build with ASan + UBSan
mise run test
mise run ci           # the short checks, which GitHub runs too
mise run verify       # everything a change must pass before it is merged, about an hour
```

| Task | Does |
| --- | --- |
| `doctor` | Checks the tools that the system's package manager provides |
| `configure`, `build`, `test` | The `debug` preset |
| `test:lang [path]` | The programs in `tests/lang`, or those in a directory or file of it |
| `test:concurrency [path]` | The quick check for coroutines: worker counts, `--asan`, `--race`, and the simulator of the scheduler |
| `test:gcc`, `test:release` | The same tests with GCC, and optimised |
| `fuzz <target> [seconds]` | Searches for programs that the compiler handles wrongly; `target` is `programs`, `references`, `rejected` or `frontend` |
| `bench:count` | Fails when the kernels run more instructions than the stored counts |
| `bench:compare [kernels]` | Time and memory of the kernels beside Go and Rust |
| `format`, `format:check` | Formats code, scripts and settings, or tells what is not formatted |
| `lint [files]` | Looks for mistakes with clang-tidy: in what differs from `main`, in the files named, or with `--all` everywhere |
| `lint:files` | Looks for mistakes in everything but C++: scripts, the workflow, data, Markdown |
| `ci` | The short checks, which GitHub runs for each push: format, mistakes in changed files, documentation, and the tests that the changes concern, with Clang and AddressSanitizer and with GCC. A missing program is a failure |
| `verify` | Everything: also the tests with sanitizers, those that depend on timing three times, the fuzzers, the optimised build, clang-tidy for every source that a change concerns, and the instruction counts. `QUICK=1` repeats no tests, and `TULIA_TEST_KEY=<n>` brings back the random programs of an earlier run. `PARTS="style debug"` runs only some parts, of `ci` too |
| `bench` | Catch2 micro-benchmarks |
| `docs` | API documentation; fails on undocumented symbols |

`tulia` is then in `debug/tools/tulia/`. It is built with `clang++-21` unless `CXX` names another compiler. Without `mise`, use the CMake presets directly:

```bash
CXX=clang++-21 cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

See [Compilers and checks](docs/compiler/building_and_checks.md#compilers-and-checks) for how warnings, sanitizers, and attributes are chosen.

## Using `tulia`

| Command | Does |
| --- | --- |
| `tulia run [f.tul] [-- args]` | Runs a program, which is a file with `fun main` and the files beside it that have none, and exits with the status of its `main`. Without a file, runs the one that `entry` in `tulia.toml` names; a directory works too |
| `tulia build [f.tul] [-o out]` | Makes an executable; `--emit=obj\|ir\|hir\|ast\|tokens\|layout` makes an object file, prints what one stage of the compiler made, or the size of each type and stack frame. Takes the same as `run` |
| `tulia check [f.tul ...]` | Reports errors without making anything |
| `tulia test [paths]` | Runs the functions marked `@[test]` in files named `*_test.tul`; `--filter=text` picks some by name, `--fail-fast` stops at the first failure |
| `tulia build --asan`, `--race` | Makes a program that reports uses of freed memory, or data races, caused by mistakes in `@[unsafe]` functions; also for `test` |
| `tulia explain S0041` | Shows what an error means, with a wrong and a right example |
| `tulia repl` | Reads, evaluates, and prints, one line at a time |

A file named `-` is read from standard input. `tulia help` lists the commands, `tulia help build` (or `tulia build --help`) the options of one, and `tulia --version` gives the version.

## Integer Bases & Syntax Highlights

- **Radices `2..62`**: Decimal by default; `0b` (binary), `0o` (octal), `0x` (hex), and `0z` (base 62 `[0-9A-Za-z]`). Explicit radix parsing uses `[0-9A-Z]` for bases `11..36` and extends with `[a-z]` for bases `37..62`.
- **Comments**: `//` line comments and arbitrarily nested `/* ... */` block comments.
- **Control & Memory**: `fun` declarations, unified `for` loops (`then` / `finally`), prefix `:label` blocks, explicit `yield`, deterministic `Drop`-driven `{}` scopes, `Region` arenas, and call-site `cor` coroutines.

## Documentation

Start with [the guide](docs/guide/first_program.md). [The table of contents](docs/SUMMARY.md) lists everything.

- [List of errors](docs/errors/index.md), also from `tulia explain`
- [Consolidated Language Specification](docs/specification.md)
- [Memory Model & Coroutines Architecture](docs/memory_and_coroutines.md)
- [How Tulia is tested](docs/testing.md)
- [How to contribute](CONTRIBUTING.md)
- [Compiler Architecture & Bootstrap Roadmap](docs/architecture_and_bootstrap.md)
- [ANTLR4 Formal Grammar](docs/Tulia.g4) ([lexer](docs/TuliaLexer.g4))
