#!/usr/bin/env python3
"""Formats bounded failure summaries and GitHub Actions annotations from check logs.

Used by scripts/lint.sh and scripts/verify.sh so both humans and AI agents see
enough context inline (diagnostic + source snippet + caret) without flooding
terminal logs or hitting GitHub Actions UI/annotation limits.

Usage:
    summarize_log.py lint --root <dir> --logs <dir> [--sources-count <n>]
                          [--max-findings <n>] [--annotations]
    summarize_log.py verify --kind <lint|build|test|generic> --log <file>
                            --root <dir> [--max-findings <n>] [--max-lines <n>]
                            [--annotations] [--annotation-state <file>]
"""

from __future__ import annotations

import argparse
import contextlib
import json
import os
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

ANSI_RE = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")
# Linear-time diagnostic headers (clang-tidy, Clang, GCC, Doxygen, shellcheck, actionlint, etc.)
DIAG_RE = re.compile(
    r"^(?P<file>[^:\s][^:]*):(?P<line>\d+)(?::(?P<col>\d+))?:"
    r"\s*(?P<level>fatal error|error|warning|note):\s*(?P<msg>.*)$"
)
RUFF_RE = re.compile(
    r"^(?P<file>[^:\s][^:]*):(?P<line>\d+):(?P<col>\d+):\s*(?P<msg>[A-Z]+\d+\s+.*)$"
)
RUFF_HDR_RE = re.compile(r"^(?P<msg>[A-Z]+\d+\s+.+)$")
RUFF_ARROW_RE = re.compile(r"^\s*-->\s+(?P<file>[^:\s][^:]*):(?P<line>\d+):(?P<col>\d+)$")
MARKDOWN_RE = re.compile(
    r"^(?P<file>[^:\s][^:]*):(?P<line>\d+)(?::(?P<col>\d+))?\s+"
    r"(?:error\s+)?(?P<msg>MD\d+/.*)$"
)
CATCH_RE = re.compile(r"^(?P<file>[^:\s][^:]*):(?P<line>\d+):\s*FAILED:\s*(?P<msg>.*)$")
NOT_CHECKED_RE = re.compile(r"^(?P<file>[^:\s][^:]*):\s*(?P<msg>not checked, .*)$")
CTEST_FAILED_ITEM_RE = re.compile(r"^\s*(?P<id>\d+)\s+-\s+(?P<name>.+)$")
CTEST_PREFIX_RE = re.compile(r"^(?P<id>\d+):\s?(?P<rest>.*)$")
CTEST_TEST_HDR_RE = re.compile(r"^\s*\d+/\d+\s+Test\s+#(?P<id>\d+):")

# Lines that end a compiler/clang-tidy source snippet block
SNIPPET_STOP_PREFIXES = (
    "In file included from ",
    "In function ",
    "In member function ",
    "Error while processing ",
    "Suppressed ",
    "Use -header-filter",
    "ninja: ",
    "FAILED: ",
    "ld: ",
    "collect2: ",
)
GENERATED_RE = re.compile(r"^\d+\s+(?:warning|error)s?\s+(?:and\s+\d+\s+errors?\s+)?generated\.$")

DEFAULT_MAX_FINDINGS = 20
DEFAULT_MAX_LINES = 80
DEFAULT_TEST_MAX_LINES = 120
MAX_SNIPPET_LINES = 6
MAX_TEST_BLOCK_LINES = 40
GH_ANNOTATION_CAP = 10


@dataclass
class Finding:
    """One deduplicated diagnostic finding with its optional source snippet."""

    file: str
    line: int
    col: int | None
    level: str  # "error" or "warning"
    message: str
    snippet: list[str] = field(default_factory=list)

    @property
    def key(self) -> tuple[str, int, int | None, str, str]:
        """Deduplication and sorting key."""
        return (self.file, self.line, self.col, self.level, self.message)

    def header(self) -> str:
        """Formats the single-line diagnostic header."""
        loc = f"{self.file}:{self.line}"
        if self.col is not None:
            loc = f"{loc}:{self.col}"

        return f"{loc}: {self.level}: {self.message}"


def env_int(name: str, default: int) -> int:
    """Reads a positive integer from an environment variable, falling back on invalid values."""
    raw = os.environ.get(name, "").strip()
    if not raw:
        return default

    try:
        value = int(raw)
    except ValueError:
        return default

    return value if value > 0 else default


def strip_ansi(text: str) -> str:
    """Removes ANSI terminal escape sequences."""
    return ANSI_RE.sub("", text)


def normalize_path(path: str, root: str) -> str:
    """Converts a path to a clean repo-relative POSIX path when inside root."""
    cleaned = path.strip()
    prefix = root.rstrip("/") + "/"
    if prefix != "/" and cleaned.startswith(prefix):
        cleaned = cleaned[len(prefix) :]

    while cleaned.startswith("./"):
        cleaned = cleaned[2:]

    return cleaned


def is_external_path(path: str) -> bool:
    """Returns True for system headers or fetched build-directory paths."""
    return path.startswith(("/", "build/"))


def is_snippet_terminator(line: str) -> bool:
    """Returns True when a line cannot be part of a compiler/clang-tidy source snippet."""
    stripped = line.strip()
    if not stripped:
        return True

    if any(stripped.startswith(prefix) for prefix in SNIPPET_STOP_PREFIXES):
        return True

    return bool(GENERATED_RE.match(stripped))


def parse_diagnostics(
    lines: list[str],
    root: str,
    *,
    filter_external: bool,
    errors_only: bool = False,
) -> list[Finding]:
    """Parses compiler/clang-tidy diagnostics, keeping snippets and dropping note blocks."""
    findings: list[Finding] = []
    seen: set[tuple[str, int, int | None, str, str]] = set()
    current: Finding | None = None
    in_note = False

    for raw in lines:
        line = strip_ansi(raw).rstrip("\r\n")
        match = DIAG_RE.match(line)
        if match:
            level = match.group("level")
            if level == "note":
                current = None
                in_note = True
                continue

            in_note = False
            norm_level = "error" if level in ("error", "fatal error") else "warning"
            if errors_only and norm_level != "error":
                current = None
                continue

            path = normalize_path(match.group("file"), root)
            if filter_external and is_external_path(path):
                current = None
                continue

            col_text = match.group("col")
            finding = Finding(
                file=path,
                line=int(match.group("line")),
                col=int(col_text) if col_text is not None else None,
                level=norm_level,
                message=match.group("msg").strip(),
            )
            if finding.key in seen:
                current = None
                continue

            seen.add(finding.key)
            findings.append(finding)
            current = finding
            continue

        if in_note or current is None:
            continue

        if is_snippet_terminator(line) or len(current.snippet) >= MAX_SNIPPET_LINES:
            current = None
            continue

        current.snippet.append(line)

    return findings


def parse_generic_annotations(lines: list[str], root: str) -> list[Finding]:
    """Extracts file:line findings from generic check logs (Doxygen, ruff, markdown, Catch2)."""
    findings: list[Finding] = []
    seen: set[tuple[str, int, int | None, str, str]] = set()

    def add(path: str, line_no: int, col: int | None, level: str, msg: str) -> None:
        norm_path = normalize_path(path, root)
        if is_external_path(norm_path):
            return

        finding = Finding(norm_path, line_no, col, level, msg.strip())
        if finding.key not in seen:
            seen.add(finding.key)
            findings.append(finding)

    pending_ruff_msg: str | None = None
    for raw in lines:
        line = strip_ansi(raw).rstrip("\r\n")
        if pending_ruff_msg is not None and (match := RUFF_ARROW_RE.match(line)):
            add(
                match.group("file"),
                int(match.group("line")),
                int(match.group("col")),
                "error",
                pending_ruff_msg,
            )
            pending_ruff_msg = None
            continue

        pending_ruff_msg = None
        if match := DIAG_RE.match(line):
            level = match.group("level")
            if level == "note":
                continue

            norm_level = "error" if level in ("error", "fatal error") else "warning"
            col_text = match.group("col")
            add(
                match.group("file"),
                int(match.group("line")),
                int(col_text) if col_text is not None else None,
                norm_level,
                match.group("msg"),
            )
        elif match := RUFF_RE.match(line):
            add(
                match.group("file"),
                int(match.group("line")),
                int(match.group("col")),
                "error",
                match.group("msg"),
            )
        elif match := RUFF_HDR_RE.match(line):
            pending_ruff_msg = match.group("msg")
        elif match := MARKDOWN_RE.match(line):
            col_text = match.group("col")
            add(
                match.group("file"),
                int(match.group("line")),
                int(col_text) if col_text is not None else None,
                "error",
                match.group("msg"),
            )
        elif match := CATCH_RE.match(line):
            msg = match.group("msg").strip() or "test assertion failed"
            add(match.group("file"), int(match.group("line")), None, "error", msg)

    return findings


def escape_gh_property(value: str) -> str:
    """Escapes a GitHub Actions workflow command property value."""
    return (
        value.replace("%", "%25")
        .replace("\r", "%0D")
        .replace("\n", "%0A")
        .replace(":", "%3A")
        .replace(",", "%2C")
    )


def escape_gh_data(value: str) -> str:
    """Escapes a GitHub Actions workflow command message body."""
    return value.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")


def load_annotation_counts(state_path: Path | None) -> dict[str, int]:
    """Loads persisted per-step annotation counts if a state file is provided."""
    counts = {"error": 0, "warning": 0}
    if state_path is None or not state_path.exists():
        return counts

    try:
        loaded = json.loads(state_path.read_text(encoding="utf-8"))
        for key in ("error", "warning"):
            if isinstance(loaded.get(key), int):
                counts[key] = loaded[key]
    except (OSError, ValueError):
        pass

    return counts


def save_annotation_counts(state_path: Path | None, counts: dict[str, int]) -> None:
    """Persists per-step annotation counts when a state file is provided."""
    if state_path is None:
        return

    with contextlib.suppress(OSError):
        state_path.write_text(json.dumps(counts), encoding="utf-8")


def emit_annotations(findings: list[Finding], state_path: Path | None = None) -> None:
    """Emits GitHub Actions ::warning / ::error commands up to GitHub's 10-per-level cap."""
    counts = load_annotation_counts(state_path)
    dropped = {"error": 0, "warning": 0}

    for finding in findings:
        level = "error" if finding.level == "error" else "warning"
        if counts[level] >= GH_ANNOTATION_CAP:
            dropped[level] += 1
            continue

        counts[level] += 1
        props = [f"file={escape_gh_property(finding.file)}", f"line={finding.line}"]
        if finding.col is not None:
            props.append(f"col={finding.col}")

        print(f"::{level} {','.join(props)}::{escape_gh_data(finding.message)}")

    save_annotation_counts(state_path, counts)

    total_dropped = dropped["error"] + dropped["warning"]
    if total_dropped > 0:
        print(
            f"(omitted {total_dropped} further GitHub annotations due to "
            f"the {GH_ANNOTATION_CAP}-per-level step limit)"
        )


def read_lines(path: Path) -> list[str]:
    """Reads a text log safely, replacing any invalid UTF-8 bytes."""
    return path.read_text(encoding="utf-8", errors="replace").splitlines()


def format_finding_blocks(
    findings: list[Finding],
    max_findings: int,
    extra_lines: list[str] | None = None,
) -> list[str]:
    """Formats up to max_findings detailed blocks plus a 1-line remainder summary."""
    out: list[str] = []
    shown = findings[:max_findings]
    for finding in shown:
        out.append(finding.header())
        out.extend(finding.snippet)

    extras = extra_lines or []
    remaining_budget = max(0, max_findings - len(shown))
    shown_extras = extras[:remaining_budget]
    out.extend(shown_extras)

    omitted_findings = findings[max_findings:]
    omitted_extras = extras[remaining_budget:]
    omitted_count = len(omitted_findings) + len(omitted_extras)
    if omitted_count > 0:
        omitted_files = {f.file for f in omitted_findings}
        for line in omitted_extras:
            omitted_files.add(line.split(":", 1)[0])

        out.append(f"... and {omitted_count} more findings in {len(omitted_files)} files")

    return out


def collect_lint_failures(logs_dir: Path, root: str) -> tuple[list[str], list[Finding]]:
    """Extracts compile/crash failure lines and annotations from lint-logs/failed."""
    failed_file = logs_dir / "failed"
    if not failed_file.exists():
        return [], []

    messages: list[str] = []
    annotations: list[Finding] = []
    for source in sorted({line.strip() for line in read_lines(failed_file) if line.strip()}):
        log_path = logs_dir / f"{source.replace('/', '.')}.txt"
        reason = "failed"
        err_line = 1
        err_col: int | None = None
        if log_path.exists():
            log_lines = read_lines(log_path)
            found_err = False
            for raw in log_lines:
                clean = strip_ansi(raw).strip()
                if match := DIAG_RE.match(clean):
                    if match.group("level") in ("error", "fatal error"):
                        reason = match.group("msg").strip()
                        norm_file = normalize_path(match.group("file"), root)
                        if norm_file == source:
                            err_line = int(match.group("line"))
                            col_text = match.group("col")
                            err_col = int(col_text) if col_text is not None else None

                        found_err = True
                        break
                elif "error: " in clean:
                    reason = clean.split("error: ", 1)[1].strip()
                    found_err = True
                    break

            if not found_err:
                non_empty = [strip_ansi(ln).strip() for ln in log_lines if ln.strip()]
                if non_empty:
                    reason = non_empty[-1]

        messages.append(f"{source}: not checked, since it does not compile: {reason}")
        annotations.append(
            Finding(
                file=source,
                line=err_line,
                col=err_col,
                level="error",
                message=f"not checked, since it does not compile: {reason}",
            )
        )

    return messages, annotations


def run_lint(args: argparse.Namespace) -> int:
    """Summarizes per-file clang-tidy logs in a directory."""
    logs_dir = Path(args.logs)
    root = str(Path(args.root).resolve())
    max_findings = args.max_findings or env_int("MAX_FINDINGS", DEFAULT_MAX_FINDINGS)

    all_findings: list[Finding] = []
    seen: set[tuple[str, int, int | None, str, str]] = set()
    for log_file in sorted(logs_dir.glob("*.cpp.txt")):
        for finding in parse_diagnostics(read_lines(log_file), root, filter_external=True):
            if finding.key not in seen:
                seen.add(finding.key)
                all_findings.append(finding)

    all_findings.sort(key=lambda item: item.key)
    failed_msgs, failed_annotations = collect_lint_failures(logs_dir, root)

    total = len(all_findings) + len(failed_msgs)
    if total == 0:
        return 0

    for line in format_finding_blocks(all_findings, max_findings, failed_msgs):
        print(line)

    sources_count = args.sources_count
    print(f"{total} findings in {sources_count} sources; full logs in {logs_dir}", file=sys.stderr)

    if args.annotations:
        emit_annotations(all_findings + failed_annotations)

    return 1


def summarize_ctest(lines: list[str], max_lines: int) -> list[str]:
    """Extracts failing test blocks and the final FAILED summary from a CTest log."""
    summary_idx: int | None = None
    for idx, raw in enumerate(lines):
        if "The following tests FAILED:" in raw:
            summary_idx = idx
            break

    if summary_idx is None:
        return summarize_generic_lines(lines, max_lines)

    summary_lines = [strip_ansi(raw).rstrip() for raw in lines[summary_idx:]]
    failed_set = {
        match.group("id")
        for line in summary_lines[1:]
        if (match := CTEST_FAILED_ITEM_RE.match(line))
    }

    blocks: list[str] = []
    per_test_counts: dict[str, int] = {}
    per_test_omitted: dict[str, int] = {}
    body_budget = max(20, max_lines - len(summary_lines) - 2)

    for raw in lines[:summary_idx]:
        clean = strip_ansi(raw).rstrip()
        match = CTEST_PREFIX_RE.match(clean) or CTEST_TEST_HDR_RE.match(clean)
        tid = match.group("id") if match and match.group("id") in failed_set else None

        if tid is None:
            continue

        count = per_test_counts.get(tid, 0)
        if count < MAX_TEST_BLOCK_LINES and len(blocks) < body_budget:
            blocks.append(clean)
            per_test_counts[tid] = count + 1
        else:
            per_test_omitted[tid] = per_test_omitted.get(tid, 0) + 1

    omitted_total = sum(per_test_omitted.values())
    if omitted_total > 0:
        blocks.append(f"... ({omitted_total} more test output lines omitted)")

    if blocks:
        blocks.append("")

    blocks.extend(summary_lines)
    return blocks


def summarize_generic_lines(lines: list[str], max_lines: int) -> list[str]:
    """Returns up to max_lines from the head of a log, noting how many lines were omitted."""
    cleaned = [strip_ansi(raw).rstrip() for raw in lines]
    if len(cleaned) <= max_lines:
        return cleaned

    omitted = len(cleaned) - max_lines
    return [*cleaned[:max_lines], f"... ({omitted} more lines omitted)"]


def run_verify(args: argparse.Namespace) -> int:
    """Prints a bounded summary of a failed verify.sh log and optional GitHub annotations."""
    log_path = Path(args.log)
    if not log_path.exists():
        return 0

    root = str(Path(args.root).resolve())
    max_findings = args.max_findings or env_int("MAX_FINDINGS", DEFAULT_MAX_FINDINGS)
    lines = read_lines(log_path)
    state_path = Path(args.annotation_state) if args.annotation_state else None
    kind = args.kind

    if kind == "lint":
        # lint.sh already curated and capped its findings; print it without tail-truncating.
        ceiling = args.max_lines or max(300, max_findings * (MAX_SNIPPET_LINES + 2) + 20)
        for line in summarize_generic_lines(lines, ceiling):
            print(line)

        if args.annotations:
            findings = parse_diagnostics(lines, root, filter_external=True)
            for raw in lines:
                if match := NOT_CHECKED_RE.match(strip_ansi(raw).rstrip()):
                    findings.append(
                        Finding(
                            file=normalize_path(match.group("file"), root),
                            line=1,
                            col=None,
                            level="error",
                            message=match.group("msg").strip(),
                        )
                    )

            emit_annotations(findings, state_path)

        return 0

    if kind == "build":
        errors = parse_diagnostics(lines, root, filter_external=False, errors_only=True)
        if errors:
            for line in format_finding_blocks(errors, max_findings):
                print(line)

            if args.annotations:
                emit_annotations(errors, state_path)

            return 0

        # Linker, CMake, or Ninja failure without structured compiler error lines
        max_lines = args.max_lines or env_int("MAX_LOG_LINES", DEFAULT_MAX_LINES)
        for line in summarize_generic_lines(lines, max_lines):
            print(line)

        if args.annotations:
            emit_annotations(parse_generic_annotations(lines, root), state_path)

        return 0

    if kind == "test":
        max_lines = args.max_lines or env_int("MAX_LOG_LINES", DEFAULT_TEST_MAX_LINES)
        for line in summarize_ctest(lines, max_lines):
            print(line)

        if args.annotations:
            emit_annotations(parse_generic_annotations(lines, root), state_path)

        return 0

    max_lines = args.max_lines or env_int("MAX_LOG_LINES", DEFAULT_MAX_LINES)
    for line in summarize_generic_lines(lines, max_lines):
        print(line)

    if args.annotations:
        emit_annotations(parse_generic_annotations(lines, root), state_path)

    return 0


def build_parser() -> argparse.ArgumentParser:
    """Builds the CLI argument parser."""
    parser = argparse.ArgumentParser(description="Summarize check logs and emit CI annotations.")
    sub = parser.add_subparsers(dest="command", required=True)

    lint_cmd = sub.add_parser("lint", help="Summarize clang-tidy per-file logs.")
    lint_cmd.add_argument("--root", required=True)
    lint_cmd.add_argument("--logs", required=True)
    lint_cmd.add_argument("--sources-count", type=int, default=0)
    lint_cmd.add_argument("--max-findings", type=int, default=0)
    lint_cmd.add_argument("--annotations", action="store_true")

    verify_cmd = sub.add_parser("verify", help="Summarize a failed verify.sh check log.")
    verify_cmd.add_argument("--kind", choices=("lint", "build", "test", "generic"), required=True)
    verify_cmd.add_argument("--log", required=True)
    verify_cmd.add_argument("--root", required=True)
    verify_cmd.add_argument("--max-findings", type=int, default=0)
    verify_cmd.add_argument("--max-lines", type=int, default=0)
    verify_cmd.add_argument("--annotations", action="store_true")
    verify_cmd.add_argument("--annotation-state", default="")
    return parser


def main(argv: list[str] | None = None) -> int:
    """CLI entry point."""
    args = build_parser().parse_args(argv)
    if args.command == "lint":
        return run_lint(args)

    return run_verify(args)


if __name__ == "__main__":
    raise SystemExit(main())
