#!/usr/bin/env python3
"""Unit tests for scripts/summarize_log.py."""

from __future__ import annotations

import contextlib
import io
import tempfile
import unittest
from pathlib import Path

import summarize_log


def run_cli(*args: str) -> tuple[int, str, str]:
    """Runs summarize_log.main and captures (exit_code, stdout, stderr)."""
    out = io.StringIO()
    err = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = summarize_log.main(list(args))

    return code, out.getvalue(), err.getvalue()


class LintSummaryTests(unittest.TestCase):
    """Tests for `summarize_log.py lint`."""

    def test_keeps_snippet_drops_notes_and_deduplicates(self) -> None:
        """Header findings are deduplicated; snippets stay; note blocks are omitted."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "repo"
            logs = root / "build" / "lint-logs"
            logs.mkdir(parents=True)
            sample = (
                f"{root}/lib/diag/a.cpp:10:5: warning: unchecked access [bugprone-check]\n"
                "   10 |   return *opt;\n"
                "      |          ^~~~\n"
                f"{root}/lib/diag/a.cpp:8:3: note: optional declared here\n"
                "    8 |   std::optional<int> opt;\n"
                "      |   ^\n"
                "/usr/include/foo.h:1:1: warning: system warning [misc]\n"
                "    1 | int x;\n"
                f"{root}/build/_deps/x.h:2:1: warning: dep warning [misc]\n"
            )
            (logs / "a.cpp.txt").write_text(sample, encoding="utf-8")
            (logs / "b.cpp.txt").write_text(sample, encoding="utf-8")

            code, out, err = run_cli(
                "lint",
                "--root",
                str(root),
                "--logs",
                str(logs),
                "--sources-count",
                "2",
                "--annotations",
            )

            self.assertEqual(code, 1)
            self.assertIn("lib/diag/a.cpp:10:5: warning: unchecked access [bugprone-check]", out)
            self.assertIn("   10 |   return *opt;", out)
            self.assertIn("      |          ^~~~", out)
            self.assertNotIn("note: optional declared here", out)
            self.assertNotIn("std::optional<int> opt;", out)
            self.assertNotIn("/usr/include/foo.h", out)
            self.assertNotIn("build/_deps/x.h", out)
            self.assertEqual(out.count("unchecked access [bugprone-check]"), 2)
            self.assertIn(
                "::warning file=lib/diag/a.cpp,line=10,col=5::unchecked access [bugprone-check]",
                out,
            )
            self.assertIn("1 findings in 2 sources", err)

    def test_caps_findings_and_annotations_and_handles_invalid_utf8(self) -> None:
        """Findings cap at --max-findings; GitHub annotations cap at 10 per level."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "repo"
            logs = root / "logs"
            logs.mkdir(parents=True)
            lines = []
            for idx in range(1, 15):
                lines.append(f"{root}/lib/f{idx}.cpp:{idx}:2: warning: msg {idx}, 100% [chk]\n")
                lines.append(f"  {idx} | bad();\n")
                lines.append("    | ^\n")

            raw_bytes = "".join(lines).encode("utf-8") + b"\xff\xfe\n"
            (logs / "many.cpp.txt").write_bytes(raw_bytes)

            code, out, _ = run_cli(
                "lint",
                "--root",
                str(root),
                "--logs",
                str(logs),
                "--sources-count",
                "1",
                "--max-findings",
                "3",
                "--annotations",
            )

            self.assertEqual(code, 1)
            self.assertIn("... and 11 more findings in 11 files", out)
            self.assertEqual(out.count("::warning "), 10)
            self.assertIn("msg 1, 100%25 [chk]", out)
            self.assertIn("omitted 4 further GitHub annotations", out)

    def test_failed_compile_and_crash_emit_error_annotations(self) -> None:
        """Sources listed in logs/failed produce compile/crash lines and ::error annotations."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "repo"
            logs = root / "logs"
            logs.mkdir(parents=True)
            (logs / "failed").write_text("lib/a.cpp\nlib/b.cpp\n", encoding="utf-8")
            (logs / "lib.a.cpp.txt").write_text(
                "/usr/include/x.h:1:1: error: incomplete type\n",
                encoding="utf-8",
            )
            (logs / "lib.b.cpp.txt").write_text("Stack dump\n", encoding="utf-8")

            code, out, _ = run_cli(
                "lint",
                "--root",
                str(root),
                "--logs",
                str(logs),
                "--sources-count",
                "2",
                "--annotations",
            )

            self.assertEqual(code, 1)
            self.assertIn("lib/a.cpp: not checked, since it does not compile: incomplete type", out)
            self.assertIn("lib/b.cpp: not checked, since it does not compile: Stack dump", out)
            self.assertIn("::error file=lib/a.cpp,line=1::", out)
            self.assertIn("::error file=lib/b.cpp,line=1::", out)


class VerifySummaryTests(unittest.TestCase):
    """Tests for `summarize_log.py verify` across all check kinds."""

    def test_build_extracts_errors_without_notes(self) -> None:
        """Compiler errors keep snippet+caret and drop note blocks."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "repo"
            log = root / "build.log"
            root.mkdir()
            log.write_text(
                f"{root}/lib/x.cpp:4:9: warning: unused [Wunused]\n"
                "  4 | int y;\n"
                f"{root}/lib/x.cpp:7:3: error: no matching function\n"
                "  7 |   foo(1);\n"
                "    |   ^~~\n"
                f"{root}/lib/x.cpp:1:6: note: candidate not viable\n"
                "  1 | void foo();\n"
                "ninja: build stopped: subcommand failed.\n",
                encoding="utf-8",
            )

            code, out, _ = run_cli(
                "verify",
                "--kind",
                "build",
                "--log",
                str(log),
                "--root",
                str(root),
                "--annotations",
            )

            self.assertEqual(code, 0)
            self.assertIn("lib/x.cpp:7:3: error: no matching function", out)
            self.assertIn("  7 |   foo(1);", out)
            self.assertNotIn("note: candidate not viable", out)
            self.assertNotIn("warning: unused", out)
            self.assertIn("::error file=lib/x.cpp,line=7,col=3::no matching function", out)

    def test_ctest_keeps_failed_blocks_and_summary_drops_passing(self) -> None:
        """CTest summary keeps failed test output and FAILED list, omitting passed tests."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "repo"
            log = root / "test.log"
            root.mkdir()
            log.write_text(
                "1/2 Test #1: test_ok ...........   Passed    0.01 sec\n"
                "2/2 Test #2: test_bad ..........***Failed    0.02 sec\n"
                "2: tests/bad.cpp:42: FAILED:\n"
                "2:   CHECK( 1 == 2 )\n"
                "The following tests FAILED:\n"
                "\t  2 - test_bad (Failed)\n",
                encoding="utf-8",
            )

            code, out, _ = run_cli(
                "verify",
                "--kind",
                "test",
                "--log",
                str(log),
                "--root",
                str(root),
                "--annotations",
            )

            self.assertEqual(code, 0)
            self.assertNotIn("test_ok", out)
            self.assertIn("2/2 Test #2: test_bad", out)
            self.assertIn("2: tests/bad.cpp:42: FAILED:", out)
            self.assertIn("The following tests FAILED:", out)
            self.assertIn("2 - test_bad (Failed)", out)

    def test_generic_caps_lines_and_parses_doxygen_ruff_markdown(self) -> None:
        """Generic logs show bounded head and emit file:line annotations across tools."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "repo"
            log = root / "files.log"
            state = root / "state.json"
            root.mkdir()
            log.write_text(
                f"{root}/include/a.hpp:12: warning: undocumented param\n"
                "scripts/a.py:3:8: F401 `os` imported but unused\n"
                "SIM105 Use contextlib.suppress\n"
                "   --> scripts/b.py:7:5\n"
                "docs/a.md:9 MD013/line-length Line length\n" + "extra\n" * 10,
                encoding="utf-8",
            )

            code, out, _ = run_cli(
                "verify",
                "--kind",
                "generic",
                "--log",
                str(log),
                "--root",
                str(root),
                "--max-lines",
                "5",
                "--annotations",
                "--annotation-state",
                str(state),
            )

            self.assertEqual(code, 0)
            self.assertIn("... (10 more lines omitted)", out)
            self.assertIn("::warning file=include/a.hpp,line=12::undocumented param", out)
            self.assertIn("::error file=scripts/a.py,line=3,col=8::F401", out)
            self.assertIn("::error file=scripts/b.py,line=7,col=5::SIM105", out)
            self.assertIn("::error file=docs/a.md,line=9::MD013/line-length", out)


if __name__ == "__main__":
    unittest.main()
