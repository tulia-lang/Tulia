# Diagnostic Style Guide

Every compiler error, compiler warning, and runtime trap follows one style so messages are calm, consistent, and actionable. This guide applies to all diagnostic families (`L*`, `P*`, `M*`, `S*`, `W*`, `RT*`), the short titles in `include/tulia/diag/codes.def`, and the reference pages in [docs/errors/](../errors/index.md).

## Codes and Permanence

- **One code, one meaning.** Each entry in `include/tulia/diag/codes.def` identifies one kind of mistake or trap.
- **Codes are permanent.** Once a code is published, its meaning never changes and removed numbers are never reused. A code that a release had keeps its line in `codes.def`, as a `TULIA_RETIRED_CODE`, and a short page that says since when it is gone and why, so that `tulia explain` and old links still work. Name it in `CHANGELOG.md` too. Using its number again does not compile.
- **Keep `codes.def` and `docs/errors/` in sync.** Every code has a page `docs/errors/<CODE>.md` whose heading matches `# <CODE>: <title>` from `codes.def`, plus `## Message`, `## Cause`, `## Fix`, and `Rule:` sections.

## Primary Message Templates

The primary headline must be **self-contained** so `--error-format=short` makes sense on a single line without reading a snippet.

| Family | Pattern | Examples |
| --- | --- | --- |
| Semantic and module errors (`S*`, `M*`) | Uniform action-first (`cannot <verb> ...`) naming both sides where applicable | ``cannot initialize `b` of type `i64` with `{ x: i64 }` ``, ``cannot assign `a` of type `{ x: i64 }` to `b` (expected `i64`)``, ``cannot return `str` from `foo` (expected `i64`)``, ``cannot call `sync.Atomic` with 1 positional argument (expected 0)``, ``cannot find `Vec` in this scope`` |
| Lexer and parser (`L*`, `P*`) | Token-focused (`expected ...`, `unexpected ...`, `unterminated ...`) | ``expected `;`, found `}` ``, ``unterminated string literal``, ``unexpected token `else` at top level`` |
| Warnings (`W*`) | Factual state | ``unused variable `x` ``, ``unused import `std/io` ``, ``unreachable code`` |
| Runtime traps (`RT*`) | Failed operation with runtime values, plus variable or expression names when available | ``index `i` (5) is out of range for `items` (length 3)``, ``cannot divide `10` by zero``, ``reference into a region that was reset`` |

Because a runtime trap prints `file:line:col` without a highlighted source snippet, include the variable or expression name alongside the runtime values whenever the compiler can pass it down.

### Before and After

```text
before:  'b' must be 'i64', not '{ x: i64 }'
after:   cannot initialize `b` of type `i64` with `{ x: i64 }`

before:  'Atomic' takes 0 argument(s) without a name
after:   cannot call `sync.Atomic` with 1 positional argument (expected 0)
```

## Typography and Vocabulary

- **Lowercase start.** Start messages, notes, and hints with a lowercase letter, unless the first word is a capitalized backticked name such as `` `Send` `` or `` `RefCell` ``.
- **No trailing period.** Primary messages, secondary note labels, and hints never end with `.`.
- **Single line.** Primary messages and secondary note labels must not contain embedded newlines.
- **Backticks for all code elements.** Wrap types, variable names, function names, keywords, attributes, tokens, operators, module paths, and signatures in backticks: `` `i64` ``, `` `b` ``, `` `move` ``, `` `@[unsafe]` ``, `` `;` ``. Never use single quotes `'...'` for code elements.
- **Real singular and plural.** Choose singular or plural from the count (`1 argument`, `2 arguments`). Never write `argument(s)`, `item(s)`, or `parameter(s)`.
- **ASCII only.** Use only printable ASCII characters in diagnostic strings, notes, and hints.
- **Plain English, no compiler jargon.** Describe what the programmer wrote, not internal compiler machinery:

| Avoid | Use instead |
| --- | --- |
| `unresolved identifier` | `unknown name` / ``cannot find `x` in this scope`` |
| `lvalue` / `rvalue` | `assignable value` / `temporary value` |
| `monomorphization` | `generic instantiation` |
| `Unicode scalar` | `character` |
| `format spec` / `trailing characters` | `format specifier` / `extra characters` |
| `stale generational region pointer dereference` | `reference into a region that was reset` |
| `argument(s)` | `1 argument` / `2 arguments` |

## Secondary Spans (`related`) and Callee Signatures

Use `Diagnostic::related` (`tulia::diag::RelatedSpan`) to attach secondary locations and context without crowding the primary headline:

- **Spanned notes** (`span` set): highlight another source location with `---` underlines. Use them for move/borrow origins (`` `x` was moved here``), duplicate definitions (``previous definition of `foo` here``), type-annotation origins (``expected `i64` because of this annotation``), and `std` constraint sites when the primary span is at the user's call site.
- **Spanless notes** (`span = std::nullopt`): render as `= note: ...` below the primary snippet when no source span is available (such as built-in signatures).

### Callee Signatures on Call and Argument Errors

For call and argument errors (`S0016`, `S0056`, `S0009`, and argument-type `S0010`), attach a `related` note showing the callee signature (pointing at its declaration when available, or as a spanless `= note:` for built-ins). Always make defaulted and variadic parameters explicit in the signature:

- **Defaulted parameters**: include `= <default>` (or `= ...` if the default expression is complex), e.g. `port: u16 = 443`.
- **Variadic parameters**: include the `...` prefix, e.g. `...opts: Option`.

```text
error[S0016]: cannot call `sync.Atomic` with 1 positional argument (expected 0)
  --> main.tul:4:13
   |
 4 |     var a = sync.Atomic(false);
   |             ^^^^^^^^^^^^^^^^^^
   = note: `sync.Atomic` has signature `fun new(initial: T) -> Atomic![T]`
   |
   = hint: pass `initial` by name: `sync.Atomic(initial: false)`
```

```text
error[S0016]: cannot call `connect` with 0 arguments (expected at least 1)
  --> main.tul:8:5
   |
 8 |     connect();
   |     ^^^^^^^^^
note: `connect` has signature `fun connect(host: str, port: u16 = 443, ...opts: Opt)`
  --> net.tul:1:9
   |
 1 | pub fun connect(host: str, port: u16 = 443, ...opts: Opt) {}
   |         -------
   |
   = hint: pass `host` as the first argument: `connect("example.com")`
```

In `--error-format=short`, each `RelatedSpan` renders as its own `file:line:col: note: ...` line immediately after the primary diagnostic.

## Hints (`= hint:`)

- **Only when high-confidence.** Include a `hint` only when there is a concrete, reliable fix or next step. Omit the hint rather than guessing or repeating the error message.
- **Single-line lowercase prose.** Start lowercase, omit a trailing period, and put suggested code inline in backticks:
  - ``= hint: pass `initial` by name: `sync.Atomic(initial: false)` ``
  - ``= hint: extract the field with `a.x` or change the type of `b` to `{ x: i64 }` ``
  - ``= hint: add `move` before `x` to transfer ownership``
- **Every code-bearing hint must compile.** Whenever a hint suggests Tulia code, cover it with a test that confirms the suggested fix compiles.

## Checklist for New or Updated Diagnostics

- Primary headline follows the family template, starts lowercase, has no trailing period, and fits on one line.
- All code elements use backticks (no single quotes `'...'`), real singular/plural, ASCII-only, and plain English.
- Related origins or callee signatures (with defaulted and variadic parameters shown clearly) are attached via `Diagnostic::related` where helpful.
- Hints are single-line, high-confidence, and tested to compile when they include Tulia code.
- If a code was added or its `codes.def` title changed, `docs/errors/<CODE>.md`, `docs/errors/index.md`, and `docs/SUMMARY.md` match.
