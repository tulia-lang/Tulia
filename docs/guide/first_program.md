# First program

Everybody who learns a language starts by saying hello, and so do we. In this chapter you write a program that greets the world, then one that greets whoever you name. After that we make a mistake on purpose, because knowing how to read an error message is half of learning a language.

You need `tulia`, the compiler, and any text editor. The [README](../../README.md) says how to get `tulia`.

## At a glance

- A program starts in the function `main`.
- `tulia run hello.tul` compiles a program and runs it.
- The compiler reads the whole program before anything runs. Every mistake it finds has a place and a code, such as `S0010`, and `tulia explain S0010` tells you more.
- The examples in this book are whole programs. Type them in, run them, and change them.

## Saying hello: `main` and `println`

Put this in a file named `hello.tul`:

```tulia run
fun main() {
    println("Hello!"); // prints one line
}
```

```text output
Hello!
```

Then run it:

```text
tulia run hello.tul
```

`fun` declares a function, a piece of a program with a name, and the braces hold what it does. The one with the name `main` is special: the program starts at its opening brace and is over at its closing one. `println` is a function too. It prints a line, and it is always there.

Text stands between double quotes, and a statement ends with a semicolon. What follows `//` is a comment, which is for people and not for the compiler.

> [!TIP]
> **Try it:** remove the semicolon and run the program again. The message says what the compiler expected, and where ([`P0001`](../errors/P0001.md)).

## Putting values into text: `f"..."`

A greeting for one person is a start. If the name has a place of its own in the program, it can be used more than once:

```tulia run
fun main() {
    const name = "Ada";            // from here on, `name` stands for "Ada"
    println(f"Hello, {name}!");
    println(f"Goodbye, {name}. And by the way, 2 + 3 is {2 + 3}.");
}
```

```text output
Hello, Ada!
Goodbye, Ada. And by the way, 2 + 3 is 5.
```

`const` gives a value a name. The `f` in front of the quotes makes a **format string**: whatever stands between `{` and `}` is computed and put into the text. Without the `f`, the braces would be printed as they are.

## Reading an argument: `import` and `env.arg`

So far, greeting somebody else means changing the program. It is nicer to name them when the program is started:

```tulia run
import "std/env";

/// Greets whoever is named on the command line.
fun main() {
    const name = env.arg(1).unwrap_or("world"); // the first argument, or "world"
    println(f"Hello, {name}!");
}
```

```text output
Hello, world!
```

What comes after `--` goes to the program and not to `tulia`:

```text
tulia run hello.tul -- Ada
```

Now it prints `Hello, Ada!`. Three things in this program are new:

- `import "std/env";` makes the module `env` of the standard library known in this file. Its functions are then called with its name in front, as in `env.arg(1)`.
- There may be no argument at all, and Tulia does not let you forget that. `env.arg(1)` does not give a text but an `Option`, which holds a text or nothing. `unwrap_or` says what to take when there is nothing. The chapter on [missing values](errors.md) is about this type.
- `///` starts a comment that documents what comes after it, here the function `main`.

## When something is wrong: error codes

This program says that `count` is a whole number, an `i64`, and then gives it a text:

```tulia reject=S0010
fun main() {
    const count: i64 = "three"; // S0010: this is a text, not a number
    println(f"{count}");
}
```

The compiler refuses to run it, and prints:

```text
error[S0010]: 'count' must be 'i64', not 'str'
  --> hello.tul:2:24
   |
 1 | fun main() {
 2 |     const count: i64 = "three"; // S0010: this is a text, not a number
   |                        ^~~~~~~
 3 |     println(f"{count}");
'tulia explain S0010' shows an example
```

Read such a message from the top. The first line says what is wrong, the second where: in the file `hello.tul`, line 2, column 24. Below it stands that line with the exact place marked. Many messages end with a hint, for example when a name is misspelled:

```tulia reject=S0006
fun main() {
    const count = 3;
    println(f"{cuont}"); // S0006, with the hint: did you mean 'count'?
}
```

The code in brackets is the same for every mistake of this kind. `tulia explain S0010` shows what it means, what usually causes it, and how to fix it. The [list of errors](../errors/index.md) has the same pages.

### Warnings: `W0001`

Some programs are valid, but probably not what somebody meant. A variable that nothing uses is the usual example:

```text
warning[W0001]: 'count' is never used
  --> hello.tul:2:5
   |
 1 | fun main() {
 2 |     const count = 3;
   |     ^~~~~~~~~~~~~~~~
 3 |     println("Hello!");
   |
   = hint: remove it; or call it '_count' if it is kept on purpose, such as for its destructor
```

The codes of warnings begin with `W`, and `tulia run` runs the program anyway. `tulia build`, which makes a finished program, stops at names that are never used. With `--deny-warnings`, every warning counts as an error.

### Mistakes that only show while running

The compiler finds most mistakes before the program runs: wrong types, forgotten cases, errors that nobody looked at, and memory that is used after it was given back. Some it cannot know in advance, such as which element of a list a user asks for. When a running program comes to a point where going on would be wrong, it [stops with a message](errors.md#stopping-the-program-assert-and-panic) and a code that begins with `RT`.

In `tulia repl`, a trap does not end your session: the REPL shows the trace, clears live runtime variables, and starts a fresh session with your imports, functions, types, and compile-time constants intact. You can also fix a function or type by entering a new definition with the same name, or remove a name with `@forget`. On an interactive terminal, the REPL opens a full-screen view with output, input, and background task panes, multi-line editing, and saved history; pass `--plain` or `--no-history` when you want the simple line prompt or no saved history.

## The commands of `tulia`

| Command | Does |
| --- | --- |
| `tulia run hello.tul` | compiles a program and runs it |
| `tulia check hello.tul` | only looks for mistakes, which is quicker |
| `tulia build hello.tul -O3 -o hello` | makes a fast program, the file `hello`, that runs without `tulia` |
| `tulia test` | runs the [tests](modules.md#tests) of a project |
| `tulia repl` | starts a live session that runs each line once and keeps variables across lines (`@help` lists commands) |
| `tulia explain S0010` | explains an error |

While you write a program, use `run`. It checks more while the program runs, for example that every [number fits its type](values_and_types.md#when-a-result-does-not-fit-rt0016). For the finished program there is `build`, where `-O1` to `-O3` make it faster and leave out some of these checks.

> [!NOTE]
> A finished program runs on every processor of its kind. How to make one that uses all that your own processor can do, or one for another system, is described with the [build settings](modules.md#which-computer-a-program-is-for).

## Going on

- Numbers, text and lists: [Values and types](values_and_types.md).
- All options of a command: `tulia help run`, `tulia help build` and so on.
