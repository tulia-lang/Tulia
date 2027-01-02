# The Live REPL (`tulia repl`)

`tulia repl` compiles each line once and executes it once inside a persistent child session process. Variables keep their values at fixed heap addresses across lines, while compiler state and user declarations live in the parent process so any trap or crash in user code never brings down the REPL.

## Process Architecture

The REPL is split into three layers:

| Part | Responsibility |
| --- | --- |
| **Compiler process (parent)** | Reads input, parses `@` commands, maintains accumulated `import`s, declarations, compile-time `const`s, and session variable metadata, compiles each line to an in-memory native `.o` buffer, and restarts the session child if it exits or crashes. |
| **Session process (child)** | Launched via the same `tulia` binary (`tulia --repl-session <read_fd> <write_fd>`, hidden from `--help`). Hosts one long-lived LLVM ORC `LLJIT`, fixed-address heap slots for persistent variables, and one coroutine `Scheduler`. |
| **Screen (`ReplScreen`)** | Decouples line input and rendering via a single event stream (`ResultEvent`, `ProgramOutputEvent`, `DiagnosticEvent`, `TaskEvent`, `NoticeEvent`). Plain line I/O is the default; a full-screen TUI plugs into the same interface. |

## IPC Protocol

Compiler and session communicate over a dedicated pair of pipes using length-prefixed little-endian binary frames:

```text
[4-byte payload length][1-byte MsgKind][payload bytes...]
```

The session child's `stdin` is redirected to `/dev/null` so user programs never compete with the REPL for terminal input. Its `stdout` and `stderr` are piped separately to the parent and drained asynchronously via `poll()`, keeping program output completely isolated from protocol frames.

## Persistent Variables and Per-Line `JITDylib`s

1. **Slot allocation**: Top-level `var` and runtime `const` bindings declared on a line are marked `is_repl_export` in HIR. Codegen emits their exact `DataLayout` size and alignment plus a `void(ptr)` destructor wrapper when needed. Before loading the line's object, the parent asks the session to allocate aligned zero-initialized heap storage and a 1-byte liveness flag, binding both as absolute symbols in `MainJITDylib`.
2. **Per-line `JITDylib`s**: Each imported module, of `std` or of the project around the current directory (`import "@self/prices";`), is compiled once and loaded into `MainJITDylib`. Its object is kept over `@reset` and restarts under a hash of its source and of all that it imports, because it holds their layouts and constants too. The session keeps the sources of its modules in a `ModuleSnapshot`, so that every line is checked against the code and the values that it has. Each user line's `.o` is loaded into its own child `JITDylib` linking against `MainJITDylib`, preventing duplicate-symbol collisions for monomorphized generics, closures, and user functions while keeping closure code and destructors mapped for the life of the session.
3. **Layers**: `@reload` compiles the imports against a new snapshot and compares the hashes of the modules. If one is different, `JitEngine::begin_layer` starts a `JITDylib` that takes the changed modules. New lines look for symbols in the newest layer first, then in the older ones and in `MainJITDylib`. Old code stays loaded, because closures, destructors, and tasks may still use it. An `Any` can hold a value of an old version of a type, so the tag of a type contains the hash of its module, or how often a type of the session was replaced (`EmitOptions::type_versions`).
4. **Ownership, moves, and shadowing**: Existing session variables are injected into an outer scope of each line function (`is_repl_import`) with their current `moved` state, so using a moved variable fails with `S0012` and compile errors never mutate session state. Shadowing creates a new slot while keeping the old slot alive; on `@reset` or exit, the session runs destructors for all live and shadowed slots in reverse creation order.
5. **Escaping references**: A persistent variable may not hold a reference (`*T`, `*mut T`, `[]T`, `str` borrowed from a `String`, or a struct/container/closure holding one) past the end of its line (`S0041`). Static `str` literals and closures that capture no references are accepted.

## Coroutine Execution and Restart Boundary

Every line compiles with a coroutine copy and runs via `tulia_rt_coro_run_main` on the session's persistent `Scheduler`.

If user code traps (`panic`, out-of-bounds index, overflow), crashes (`SIGSEGV`), is killed externally (`SIGKILL`), or calls `process.exit(n)`, the parent detects the termination distinctly, reports which live runtime variables were cleared, and starts a fresh session process with all `import`s, `fun`s, `struct`s, `enum`s, `interface`s, `type`s, and compile-time `const`s preserved. Runtime `const` bindings (such as `const key = crypto.random_bytes(8);`) are cleared like `var`s and never re-executed.
