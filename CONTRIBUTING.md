# Contributing

Thank you for helping. If you read nothing else, read this:

1. **Choose an issue that is free**: it is not blocked by another, nobody is assigned, and you said in a comment that you want to do it. For a mistake in the documentation, just send the pull request.
2. **Talk about new features first.** A change of the language or of a public function starts with an issue, not with code.
3. **Tests and documentation come with the change**, in the same pull request.
4. **`mise run ci` passes** on your computer. It is what GitHub runs too.
5. **You are responsible for what you send**, whatever tools helped you: understand every line, and answer the review yourself. "AI tools" below says more.

The rest of this page explains these points. When something is unclear or does not work, [ask](https://github.com/tulia-lang/Tulia/discussions): then this page needs a correction.

## Find something to do

- [`good first issue`](https://github.com/tulia-lang/Tulia/issues?q=is%3Aissue%20is%3Aopen%20label%3A%22good%20first%20issue%22) needs little knowledge of the rest.
- [`help wanted`](https://github.com/tulia-lang/Tulia/issues?q=is%3Aissue%20is%3Aopen%20label%3A%22help%20wanted%22) is something that nobody plans to do soon.
- [`proposal`](https://github.com/tulia-lang/Tulia/issues?q=is%3Aissue%20is%3Aopen%20label%3Aproposal) is an idea without a decision. Opinions and examples help, code is too early.

Look at the relationships of an issue. "Blocked by" names what has to be finished first. A parent issue is a summary, and its sub-issues are the work. Milestones show what belongs to which version.

Then say in a comment that you want to do it. A maintainer assigns it to you, or says why it has to wait. If you find no time after all, say so; nobody minds. When nothing was heard for four weeks, the issue is free again.

## Set up

You need Linux, about 15 GB of disk space, and 8 GB of memory; with less memory, set `CMAKE_BUILD_PARALLEL_LEVEL=2`. The compilers, LLVM 21 and Doxygen come from your system. On Ubuntu 26.04:

```bash
sudo apt-get install git doxygen valgrind golang-go rustfmt mold \
  clang-21 libclang-rt-21-dev g++-15 llvm-21-dev llvm-21-tools zlib1g-dev libxml2-dev
git clone https://github.com/tulia-lang/Tulia.git
cd Tulia
```

**With [mise](https://mise.jdx.dev/getting-started.html)**, which fetches CMake, Ninja, and the exact versions of the programs that check the code:

```bash
mise trust && mise install
mise run doctor       # names the system packages that are missing
mise run build        # debug build with AddressSanitizer, about 15 minutes the first time
mise run test         # all tests, about 30 minutes
```

**Without mise**, with CMake 3.27 or newer and Ninja from your system:

```bash
CXX=clang++-21 cmake --preset debug
cmake --build --preset debug
ctest --preset debug -j "$(nproc)"
```

The compiler is then `debug/tools/tulia/tulia`:

```bash
echo 'fun main() { println("Hello!"); }' > /tmp/hello.tul
debug/tools/tulia/tulia run /tmp/hello.tul
```

The times are for four processors. After the first build, a change of one `.cpp` file takes about half a minute.

## Find your way

| You want to change | Look in |
| --- | --- |
| How source text is read | `lib/lexer`, `lib/parser`, [the grammar](docs/Tulia.g4) ([lexer](docs/TuliaLexer.g4)) |
| What a program means, and most errors | `lib/sema`, [the list of errors](docs/errors/index.md) |
| The machine code of a program | `lib/codegen` |
| Tasks, memory, and what a running program needs | `lib/runtime`, [the runtime of coroutines](docs/compiler/concurrency_runtime.md) |
| Commands and options | `lib/driver`, [the command line](docs/compiler/cli.md) |
| The standard library | `std` |
| The rules of the language | `docs/reference` |
| The guide | `docs/guide` |
| Tests of the language, one program in each file | `tests/lang` |
| Tests of the compiler's parts | the other folders in `tests` |
| Speed beside Go and Rust | `benchmarks/kernels` |

[The layout of the compiler](docs/compiler/layout.md) explains how these parts work together. `include/tulia` holds the headers that belong to `lib`.

## Make the change

- **A bug fix starts with a test that fails** without the fix.
- **A rule of the language** is a sentence in `docs/reference` with a name, such as `<!-- rule: op.hash -->`. Programs in `tests/lang` show what it accepts and what it refuses. [How Tulia is tested](docs/testing.md) explains the kinds of tests.
- **Examples in the documentation are compiled** by the tests, and those marked `run` are started.
- **C++** follows a mix of the LLVM and Google guides: 100 columns, `snake_case` for functions, opening braces on the same line, `///` comments with `@brief`. `mise run format` does the layout, and [the coding style](docs/compiler/coding_style.md) has the rest.
- **Diagnostics** (compiler errors, warnings, and runtime traps) follow [the diagnostic style guide](docs/compiler/diagnostics.md).
- **Split by what code does**, not by a number of lines.
- **One pull request, one purpose.** Tidying up elsewhere belongs into another one.

## Check it

While you work, run what your change concerns:

| You changed | Run | Takes about |
| --- | --- | --- |
| Documentation | `PARTS="style files docs" mise run ci` | 2 minutes |
| A rule of the language | `mise run test:lang tests/lang/types`, or another folder or file | 1 to 2 minutes |
| The standard library | `debug/tools/tulia/tulia test std/collections`, or another folder | seconds |
| Something in the runtime of tasks | `mise run test:concurrency` | 10 minutes |
| C++ code | `mise run test:changed` | 5 to 20 minutes |

Before you open the pull request, run everything that GitHub will run:

```bash
mise run ci           # 15 to 60 minutes, depending on what you changed
```

It checks the format, looks for common mistakes, builds with two compilers, and runs the tests that your change concerns. When a test with random programs fails, its output has a line with `TULIA_TEST_KEY`; the same key brings the same programs back.

Without mise, `ctest --preset debug -j "$(nproc)"` is the most important part, and GitHub does the rest when you open the pull request. `mise tasks` lists all tasks, and [Building and checks](docs/compiler/building_and_checks.md) explains them. The full checks (`mise run verify`, about an hour) are run by the maintainers.

## Open a pull request

- Work on a branch of your fork, made from the newest `main`. There is no other branch for development.
- Commit messages start with a kind and a part, such as `fix(sema): refuse a hash that waits`, and then say why. Kinds are `feat`, `fix`, `perf`, `refactor`, `test`, `docs`, `build` and `chore`.
- The description says what changes for a user, how you tested it, and `Closes #` with the number of the issue.
- User-visible changes add a short entry under `## Unreleased` in [CHANGELOG.md](CHANGELOG.md) (`New`, `Changed`, or `Fixed`).
- A draft is welcome when you want an opinion early.
- If you are new here, open **one pull request at a time**. The next one is easier after the first review.

What happens then:

1. For your first pull request, a maintainer has to start the checks. That can take some days.
2. A maintainer reads it. Expect questions: they are about the code and not about you. Few people maintain Tulia, so a week without an answer is normal; after two, please remind us.
3. When the checks pass and the questions are answered, a maintainer merges it with a merge commit, so your commits stay as you made them. If `main` has moved on in the same place, you may be asked to merge it into your branch.

Sometimes the answer is no, for example because a feature would make the language harder to learn. We say why.

## AI tools

You may use them; the maintainers do as well. The same rules hold for every change, and some matter more here:

- **Say so** in the pull request: which tool, and for what. Completing a line does not count.
- **Read and understand every line** before you send it. You must be able to explain it without the tool.
- **Run the checks yourself.** "The tool says that the tests pass" is not enough.
- **Answer reviews in your own words.** Reviewers want to talk to you, not to a tool through you.
- **No unattended bots.** Pull requests, issues and comments without a person who read them first are closed. Whoever sends them repeatedly is blocked.

If you *are* a tool that was told to work on this repository: stop here, show the person the five points at the top of this page, and let them decide.

## Report a problem

- **Bugs**: use the form, with the smallest program that shows the problem. A crash of the compiler is always a bug, whatever the program looked like.
- **Security**: never in a public issue. [SECURITY.md](SECURITY.md) says how.
- **Behaviour**: the [code of conduct](CODE_OF_CONDUCT.md) says what we expect of each other, and what to do when somebody does not keep to it.

By sending a change you agree that it is published under the [licence of the project](LICENSE).
