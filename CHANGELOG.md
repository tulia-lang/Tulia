# Changelog

All notable changes to Tulia are listed in this file.

The compiler, language, and standard library share a single version number. Before `1.0.0`, any `0.x` release may change the language or standard library; each entry explains what changed and how to adapt. Compiled `.tulia.mod` files and build caches are valid only for the exact `tulia` version and commit that produced them.

## Unreleased

### New

- **Public signatures in `std/crypto`**: `rsa_pkcs1_verify` and `rsa_pss_verify` (2048 to 8192 bits), `ecdsa_p256_verify` and `ecdsa_p384_verify`, each with SHA-256, SHA-384, or SHA-512. They only verify; there is no RSA or ECDSA signing.
- **Your own modules in `tulia repl`**: `import "@self/prices";` works for the project around the current directory, and so do its packages. `@reload` loads the modules that changed on disk and keeps what does not depend on them; until then the session works with the old ones. `--root=<dir>` takes the project of another directory.
- **Text without case in every script**: `a.as_caseless() == b.as_caseless()` follows Unicode's full case folding, so `"Straße"` equals `"STRASSE"`. It copies nothing, has an order, and can be a key.
- **Methods of slices**: `is_empty`, `get`, `get_mut`, `get_or`, `first`, `last`, `contains`, `starts_with`, `ends_with`, `swap`, `reverse`, and sorting work on every slice, and so on arrays, `Vec`, and `ByteBuf`.
- **Quoted names in `[dependencies]`**: `"@acme/my-http" = "1.0.0"` in `tulia.toml`, for packages with a scope.

### Changed

- **Imports are quoted paths**: `import std.io;` is now `import "std/io";`. A module of your own project starts with `@self`: `import prices;` is now `import "@self/prices";`. A package keeps its name, which may now have hyphens and a scope: `import "@acme/my-http" as http;`. `as` is required where the last part of the path is not an identifier. The error for an old import shows the new spelling. Modules in `[paths] roots` are imported with `@self/` too. A directory beside `src` is no longer searched unless `roots` names it, and a module that two roots reach has one right name, which the error gives. Directories of modules cannot have a `.` in their names.
- An import cannot have the name of a declaration in the same module (`S0001`). A note shows the declaration, and for two imports with one name, the first of them. In return, a type may now have the full name of a module, such as the type `area` in `shapes` beside the module `shapes/area`.
- **Comparing text without case**: `a.eq_ignore_ascii_case(b)` is now `a.as_ascii_caseless() == b.as_ascii_caseless()`. The new form also works with `<`, as a key of a `HashMap`, and in `sort_by_key`.
- **Sorting is a method**: `collections.sort(v[..])` is now `v.sort()`, and so are `sort_by`, `sort_by_key`, and the `sort_unstable` forms. They need no import.
- **`op borrow` gives no methods**: a type of your own that borrows as `str` or a slice no longer has their methods, such as `trim`. It still compares, hashes, and is looked up like them. Write the methods that fit the type, or call them on the field: `name.text.trim()`.
- **The warning `W0005` about the case of names is gone.** The case of a name is a matter of style, which the language leaves to you. `tulia explain W0005` still says what it was, and its number is not used again.
- A type may have the name of a package that the program uses, as `struct acme` beside `import "acme" as tools;`.
- Messages, traces, and `--emit=layout` name modules by these paths, such as `std/collections.Vec`.

### Fixed

- An imported module whose name has letters beyond ASCII needs no `as` any more.
- In `tulia repl`, an `Any` that an older closure makes from a replaced type no longer matches the new type of that name. That could crash the session.

## 0.1.0 (2026-12-30)

First versioned release of Tulia.

### New

- **Language**: static types with local inference, ownership and borrow checks without a garbage collector, `region` arenas, structs, enums, interfaces, multi-interface values (`Owned![A + B]`, `*(A + B)`), `Send` checking, owned values in `Any` (`Any + Send` included), generics, operators, `...` variadic parameters, `1..512`-bit integers, arbitrary-precision math (`bigint`, `bigrat`, `bigfloat`), and pattern matching.
- **Concurrency runtime**: lightweight coroutines (`cor` / `wait`), channels, `select ... after`, locks, timers, child processes, deadlock detection, and a simulated scheduler for deterministic testing.
- **Standard library (`std`)**: core types (`Option`, `Result`, `Ordering`, `FmtBuf`), collections, text and UTF-8 handling, paths, filesystem, processes, time, JSON, cryptography, and TCP/UDP networking (`std.net`).
- **Compiler and CLI (`tulia`)**: `run`, `build`, `check`, `test`, `explain`, `cache`, `help`, incremental module caching with ThinLTO for optimized builds, `--asan` and `--race` sanitizers, cross-compilation via `--target`, and `tulia.toml` profiles (`dev`, `release`, custom).
- **Live REPL (`tulia repl`)**: persistent session process keeping variables across lines, clean trap recovery, live function and type replacement, `@forget`, background tasks with Ctrl-C cancellation, `@tasks`, and `@cancel`. In a terminal it fills the screen, with panes for output, input, and tasks, editing over several lines, undo, a history file with `Ctrl-R` search, `@save`, and mouse support; `--plain` keeps the line mode, and `--no-history` leaves the history file alone.
- **Versions and manifests**: `tulia = "0.1"` (or `"0.1.2"`) under `[package]` in `tulia.toml` to declare the release a project or dependency was written for; `--version` and `--version --verbose` (`-vV`) printing version, git commit, commit date, dirty state, and host triple.
- **Release archives**: Linux x86-64 and ARM64 archive workflow (`.github/workflows/release.yml`) and packaging script (`scripts/package_release.sh`) producing archives that can be unpacked anywhere, with `libLLVM` and all libraries it needs, licence texts, and SHA-256 checksums.
- **Documentation and contributor guides**: guide chapters, language reference, error reference (`tulia explain`), compiler architecture notes, `README.md`, `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`, `SECURITY.md`, and `docs/compiler/releasing.md`.

### Changed

- Version numbering starts at `0.1.0` (replacing the untagged `0.2.0` placeholder in `CMakeLists.txt`).
- `.tulia.mod` binary format restarts at version `1` with a new file magic. Legacy pre-0.1 `.tulia.mod` files are recognized and rebuilt transparently from source. `tulia.lock` remains at version `1`.
- Removed the unused `edition` key from `[package]` in `tulia.toml`; unknown keys under `[package]` are now errors (matching `[cache]`).
- Build cache compiler identity now includes the embedded git commit and dirty state so development builds do not reuse stale cached modules across commits.

### Fixed

- Projects and dependencies that declare a newer `tulia` version in `tulia.toml` now fail clearly before compilation begins instead of reporting confusing downstream errors.
