# Tulia

**Simple to write. Fast to run.**

*Tulia* is Swahili for "relax, settle down", and that is how programming in it should feel. It is a compiled, statically typed language for everything from a ten-line script to a production application. You write straightforward code, and the compiler catches most mistakes before your program runs.

```tulia run
fun is_prime(n: i64) -> bool {
    for d <- 2..n {
        if d * d > n { break; }
        if n % d == 0 { return false; }
    }
    return n > 1;
}

fun count_primes(from: i64, to: i64) -> i64 {
    var count = 0;
    for n <- from..to {
        if is_prime(n) { count += 1; }
    }
    return count;
}

fun main() {
    // Two tasks, which can run at the same time
    const low = cor count_primes(0, 50_000);
    const high = cor count_primes(50_000, 100_000);
    println(f"{wait low + wait high} primes below 100,000");
}
```

```text output
9592 primes below 100,000
```

- **Easy to start.** `tulia run hello.tul` compiles and runs a file in one step. Types are inferred for local variables, and the same tool builds, checks and tests your code.
- **Memory-safe, without a garbage collector.** Every value has one owner and is cleaned up when that owner goes out of scope. The compiler checks that nothing is used after it is gone.
- **Regions for short-lived data.** Put many values in one `region` block and release their memory together when it ends.
- **Concurrency without a second kind of function.** Put `cor` before a call to run it alongside the rest of your program, and `wait` for its result. The compiler rejects code where two tasks could change the same value at once.
- **No nulls, no exceptions.** Missing values and errors are ordinary values, and the compiler won't let you ignore an error.
- **Your own types, from the start.** Structs, enums, interfaces and generics work together, with no inheritance to untangle.
- **Numbers that fit the problem.** Use integers from 1 to 512 bits wide, or `bigint` when there should be no limit.

## Where it stands

Tulia is at `0.1.0` and is young. It is good for trying out, for learning and for small tools, and not yet for programs that others depend on.

- **Pre-1.0 version policy**: the compiler, language, and standard library share one version number. Before `1.0.0`, any `0.x` release may change the language or `std`; [CHANGELOG.md](CHANGELOG.md) explains how to adapt. `.tulia.mod` files and build caches are valid only for the exact `tulia` version and commit that built them.
- **Project compatibility**: declare `tulia = "0.1"` under `[package]` in `tulia.toml` so older compilers stop early with both versions.

| Works | Not yet |
| --- | --- |
| The language as [the guide](docs/guide/first_program.md) teaches it | A `1.0` stability promise |
| Collections, text, files, processes, time, JSON, cryptography, TCP and UDP | HTTP and TLS |
| Linux on x86-64 and 64-bit ARM | macOS, Windows |
| Tasks, channels and locks; [benchmarks beside Go and Rust](benchmarks/results/report.md) | A package registry |

What comes next is on the [milestones](https://github.com/tulia-lang/Tulia/milestones).

## Install

### Ready-made archives (Linux)

Release archives for Linux on x86-64 and ARM64 are attached to [GitHub Releases](https://github.com/tulia-lang/Tulia/releases) with SHA-256 checksums. They include LLVM and the other libraries that `tulia` needs, so there is nothing to install for them. The system provides two things: glibc `2.43` or newer (Ubuntu 26.04 has it), and a C++ compiler (`clang++` or `g++`), which `tulia build` and `tulia run` use to link programs. Unpack the archive anywhere and add its `bin` to your `PATH`.

### Build from source

Tulia is built from source on Linux. You need LLVM 21 with its development files, Clang 21 (or GCC 15), CMake 3.27 or newer, and Ninja. On Ubuntu 26.04 and other systems with these packages:

```bash
sudo apt-get install clang-21 llvm-21-dev zlib1g-dev libxml2-dev cmake ninja-build git
git clone https://github.com/tulia-lang/Tulia.git
cd Tulia
CXX=clang++-21 cmake --preset release -DTULIA_ENABLE_TESTING=OFF
cmake --build --preset release
cmake --install release --component tulia --prefix ~/.local
```

The build takes about 10 minutes with four processors. It makes `~/.local/bin/tulia` and `~/.local/lib/tulia`, which holds the standard library and the runtime. `tulia` finds them from where it is, so both can be moved together; it still needs the shared library of LLVM 21, and a C++ compiler to link programs. To remove Tulia, delete the two.

When `~/.local/bin` is in your `PATH`, try it:

```bash
echo 'fun main() { println("Hello!"); }' > hello.tul
tulia run hello.tul
```

## First steps

1. Read [First program](docs/guide/first_program.md), the start of the guide. It needs no knowledge of other languages.
2. When the compiler refuses something, `tulia explain S0041` shows what an error means, with a wrong and a right example.
3. `tulia help` lists the commands, and `tulia help build` the options of one.

| Command | Does |
| --- | --- |
| `tulia run [f.tul] [-- args]` | Runs a program. Without a file, the one that `entry` in `tulia.toml` names |
| `tulia build [f.tul] [-o out]` | Makes an executable; `-O3` for a fast one |
| `tulia check [f.tul ...]` | Reports errors without making anything |
| `tulia test [paths]` | Runs the functions marked `@[test]` in files named `*_test.tul` |
| `tulia repl` | Reads, evaluates, and prints, one line at a time |

[The command line](docs/compiler/cli.md) has all of them. Editor support is in development: [tulia-lsp](https://github.com/tulia-lang/tulia-lsp) has a VS Code extension with syntax highlighting and snippets, and will hold the language server, and [tree-sitter-tulia](https://github.com/tulia-lang/tree-sitter-tulia) has a grammar for Tree-sitter. Their own pages say what works today.

## Documentation

[The table of contents](docs/SUMMARY.md) lists everything. The most useful pages:

- [The guide](docs/guide/first_program.md) teaches the language from the beginning.
- [The reference](docs/specification.md) has the exact rules.
- [The standard library](docs/stdlib_design.md), and [the list of errors](docs/errors/index.md).

## Questions, bugs, ideas

- **Questions**: ask in the [discussions](https://github.com/tulia-lang/Tulia/discussions).
- **Bugs and ideas**: [open an issue](https://github.com/tulia-lang/Tulia/issues/new/choose). A form asks for what is needed.
- **Security problems**: please report them [in private](SECURITY.md).

## Contributing

Help is welcome, from a corrected word to a new part of the library. [CONTRIBUTING](CONTRIBUTING.md) says how to find something to do, how to build Tulia, and what happens to a pull request. Everybody here follows the [code of conduct](CODE_OF_CONDUCT.md).

Tulia is free software under the [MIT licence](LICENSE).
