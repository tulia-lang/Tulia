# Language Reference: Limits & Resource Exhaustion

## 10. Runtime Resource Exhaustion

When the operating system refuses a resource request at runtime, `simple_lang` either returns a structured `Result` error for explicit I/O and process operations or terminates immediately with a documented runtime trap (`panic[RTxxxx]: ...`) rather than continuing with corrupted state.

| Resource | Failure Condition | Result / Trap | Recoverable | Controls |
| --- | --- | --- | --- | --- |
| **Memory** | Heap allocation (`String`, `Vec`, `HashMap`, `ByteBuf`, `Owned`, `Rc`, `Arc`, `Any`, closures), `Region` slabs/descriptors/deferred drops, coroutine frames/channels, `bigint`/`bigrat`/`bigfloat` | `RT0003` (out of memory) | No — stops the program | OS `RLIMIT_AS` / `RLIMIT_DATA` |
| **Memory map** | `fs.Mmap.open` (`mmap` fails with `ENOMEM`) | `Err(io.IoError)` | Yes | OS `RLIMIT_AS` / `vm.max_map_count` |
| **Threads** | OS refuses `pthread_create` or blocking calls exceed `SLANG_MAX_THREADS` | `RT0003` | No — stops the program | `SLANG_WORKERS`, `SLANG_MAX_THREADS`, `SLANG_WORKER_STACK_KB`, OS `RLIMIT_NPROC` |
| **Open files (user I/O)** | `fs.File.open`/`create`, `process.start` pipes, `socket`/`accept` (`EMFILE`/`ENFILE`) | `Err(io.IoError)` / `Err(process.ProcessError)` | Yes | OS `RLIMIT_NOFILE` |
| **Open files (runtime poller)** | Runtime `epoll_create1`, `eventfd`, or `epoll_ctl` fails when watching descriptors | `RT0003` | No — stops the program | OS `RLIMIT_NOFILE` / `fs.epoll.max_user_watches` |
| **Processes** | `process.start` / `process.run` (`EAGAIN` / `ENOMEM` / `EMFILE`) | `Err(process.ProcessError)` | Yes | OS `RLIMIT_NPROC` / `RLIMIT_NOFILE` |
| **Stack** | Call recursion or large local arrays overflow thread stack | `RT0017` (stack overflow) | No — caught via alternate signal stack | `SLANG_WORKER_STACK_KB`, OS `RLIMIT_STACK` |
| **Disk space / file size (files)** | `fs.File.write`/`write_all`/`write_str`/`pwrite`/`truncate` hits `ENOSPC` or `RLIMIT_FSIZE` (`EFBIG`; `SIGXFSZ` is ignored by the runtime) | `Err(io.IoError)` | Yes (including mid-write after partial bytes) | OS `RLIMIT_FSIZE` / filesystem quota |
| **Disk space / output (`stdout`)** | `print` / `println` flush fails (`ENOSPC`, `EFBIG`, `EIO`) | `RT0018` (output cannot be written) | No — stops the program (`EPIPE` ends quietly via `SIGPIPE`) | `io.stdout().write(...)` returns `Result` |

- **OOM-safe panic paths**: Fatal runtime traps format their messages into fixed stack buffers and flush `stderr` before attempting a stack trace, so persistent out-of-memory conditions still print `panic[RT0003]: ...` cleanly instead of aborting in `std::terminate`.
- **Optional allocations**: Non-critical runtime bookkeeping (such as allocating the alternate signal stack for `RT0017` or pre-allocating a `region`'s initial slab) degrades gracefully when memory is momentarily unavailable and only traps if a required operation subsequently fails.

---

## 11. Compiler Limits

`slangc` enforces explicit limits to prevent stack overflow, quadratic blowups, and multi-hundred-megabyte diagnostic floods on machine-generated or malformed inputs.

| Limit | Default | Kind | Error / Behavior |
| --- | --- | --- | --- |
| **Syntax nesting** | `1,000` levels | Fixed | `P0019` — blocks, expressions, types, and patterns nested deeper than 1,000 levels (`a + b + c` counts one level per operator) |
| **Type-argument nesting** | `100` levels | Fixed | `S0021` — generic type instantiation nested deeper than 100 levels |
| **Identifier length** | `1,000` bytes | Fixed | `L0012` — any identifier longer than 1,000 UTF-8 bytes |
| **Source file size** | `100 MiB` (`100M`) | `--file-size-limit=<size>` (`0` = unlimited) | Refused before reading (and while streaming `<stdin>`) |
| **Errors shown** | `100` | `--error-limit=<N>` (`0` = all) | Remaining errors omitted with a summary note |
| **Warnings shown** | `100` | `--warning-limit=<N>` (`0` = all) | Remaining warnings omitted with a summary note; counted separately from errors so warnings never hide errors or mask `--deny-warnings` / unused-item build failures |

- **Nesting**: blocks, expressions, types and patterns stand inside each other at most 1,000 levels deep; each operator of a chain such as `a + b + c` is a level (`P0019`). <!-- rule: lex.nesting -->
- **Identifier length**: an identifier is at most 1,000 UTF-8 bytes long (`L0012`). <!-- rule: lex.identifier_length -->
- **Diagnostic lines**: rendered source snippets show at most 80 Unicode characters on each side of the highlighted span (with `...` when trimmed) and shorten spans longer than 80 characters in the middle, preserving true file line and column numbers without splitting UTF-8 code points.
- **Compiler out-of-memory**: if `slangc` exhausts system memory despite these bounds, it removes any partial output files, reports `error[oom]: out of memory ...` to standard error, and exits with status `1`.
