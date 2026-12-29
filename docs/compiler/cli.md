# Command-Line Interface (`tulia`)

`tulia` follows the [Command Line Interface Guidelines](https://clig.dev), POSIX utility conventions, and GNU coding standards:

- **A command is an action** (`run`, `build`, `check`, `test`, `explain`, `repl`, `cache`, `help`). Options change how it is done, and the arguments after it are all of one kind: files, paths, or codes. A choice between kinds of output is an option (`build --emit=ir`), never a second word.
- **Options** are `--name`, with a value as `--name=value` or `--name value`; `-o <path>`, `-g`, `-O0` to `-O3`, and `-h` are the short forms. An option given to a command that does not take it is an error naming the commands that accept it.
- **Help and version**: `tulia help`, `-h`, and `--help` work everywhere; `tulia help build` and `tulia build --help` show the options of one command. `tulia --version` prints a single concise line (`tulia 0.1.0` on clean tagged releases, `tulia 0.1.0 (<short-sha>[+modified])` on development builds). `tulia --version --verbose` and `tulia -vV` also print `release`, `commit-hash`, `commit-date`, `host`, and (when dirty) `modified: true`. Help lines fit 80 columns.
- **Mistakes** suggest the nearest command or option (`did you mean 'build'?`). A retired spelling (`dump ir`, `--emit-obj`) fails loudly and names its replacement.
- **Streams and status**: generated output goes to standard output, diagnostics to standard error; a file named `-` reads standard input. Exit status is `0` on success and `1` on error, or the program's exit status for `run`.
- **Limits**: `--error-limit=<N>` (default `100`, `0` = all), `--warning-limit=<N>` (default `100`, `0` = all), and `--file-size-limit=<size>` (default `100M`, `0` = unlimited) bound diagnostic output and source reads; see [Limits & resource exhaustion](../reference/limits.md#11-compiler-limits).

All commands and options are described once in `lib/driver/command_table.hpp`; the parser, help text, and suggestions are derived from those tables.

## Interactive REPL (`tulia repl`)

`tulia repl` compiles each line once and executes it inside a persistent child session process. Variables keep their values across lines, and typing a bare variable (including `String` and `Vec`) borrows it for display without moving it.

### REPL Commands

Commands begin with `@` at the start of a line (without parentheses). A trailing `;` is optional when a command stands alone and required when chaining another command or Tulia statement (for example `@load shapes.tul; area(2.0)`). If a chained Tulia statement fails to compile, the preceding command is not applied.

| Command | Effect |
| --- | --- |
| `@help` | List available REPL commands |
| `@vars` | List live session variables and their types |
| `@type <expr>` | Print the inferred type of `<expr>` without executing it |
| `@ast <code>` | Print the parsed AST of `<code>` |
| `@hir <code>` | Print the typed HIR of `<code>` |
| `@ir <code>` | Print the emitted LLVM IR of `<code>` |
| `@load <file.tul>` | Load declarations from a file (quotes optional for paths with spaces) |
| `@tasks [id]` | List live background tasks (ID, function, state, wait reason, line) or inspect task `<id>` |
| `@cancel <id>` | Request cancellation of live background task `<id>` |
| `@forget <a, b>` | Remove variables, functions, or types (running destructors immediately) |
| `@reset` | Run destructors in reverse order, clear all state, and restart the session |
| `@quit` | Run destructors and exit (Ctrl-D and bare `exit` when no variable is named `exit` also quit) |

### Standard Input and Session Restarts

- **Piped input**: When `tulia repl`'s standard input is not a terminal, prompts (`>` and `...`) are suppressed so piped scripts produce plain output.
- **Empty session `stdin`**: The session child process has its standard input redirected to `/dev/null` so user code never competes with the REPL for terminal input; reading from `std.io` inside the REPL sees immediate EOF.
- **Traps, exits, and signals**: If a line traps (`v[10]`, `1 / 0`, `panic`, overflow), calls `process.exit(n)`, or crashes (stack overflow, `@[unsafe]` segfault), the session prints a filtered trace naming user inputs and library frames (hiding internal wrapper frames) and exits cleanly without parking worker threads. The REPL reports what happened, announces which live runtime variables were cleared, and starts a fresh session with all `import`s, functions, types, and compile-time `const`s intact. Runtime `const` bindings whose values came from running code are cleared like `var`s and never re-evaluated.
- **Replacing definitions and `@forget`**: Re-entering a function, method, generic, or type replaces the previous definition and announces affected dependents. Dependents are re-checked whenever a function's signature or semantic summary (allocation, suspension, waiting, or borrow effects) changes; any dependent that no longer checks is marked invalid until re-entered (or restored if the original signature returns). Replacing or forgetting a type drops all live variables whose types transitively depend on it in reverse creation order. `@forget` also supports chained replacement on one line (`@forget area; fun area(...) -> ... { ... }`), rolling back if the replacement fails to compile. Captured closures and tasks already running old code continue safely on their existing code pages until session exit.
- **Background tasks and Ctrl-C**: Tasks started with `cor` keep running on the session scheduler while you type at the prompt, and output they print appears asynchronously. Pressing Ctrl-C while a line runs cancels only that line's coroutine, leaving background tasks from earlier lines untouched; if a line is not yielding (for example blocked in a C call), the REPL warns you and a second Ctrl-C restarts the session cleanly (clearing variables while keeping definitions). Pressing Ctrl-C at an empty prompt clears the input line and prints a short exit hint (`@quit` or Ctrl-D). On `@quit`, Ctrl-D, or `@reset`, all live detached and handle-held background tasks are cancelled first and awaited under the configured `ExitWait` timeout (`process.set_exit_wait` / `TULIA_EXIT_TIMEOUT_MS`), naming any cancelled tasks before shutting down.
