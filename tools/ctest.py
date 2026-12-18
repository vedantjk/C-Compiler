#!/usr/bin/env python3
"""ctest.py - run the c-testsuite single-exec suite against cc89.

Usage:
    ctest.py [options]

The suite (github.com/c-testsuite/c-testsuite) is cloned on demand into
tests/c-testsuite/ (gitignored) and pinned to SUITE_COMMIT. Each test NNNNN.c
passes when cc89 compiles it, the produced binary exits 0, and the binary's
merged stdout+stderr byte-matches NNNNN.c.expected.

Failures are categorized (compile-error / bad-exit / output-diff / timeout) and
compile errors are bucketed by their first diagnostic so a sweep doubles as a
missing-feature census.

    options:
      --tags LIST      comma-separated tag filter; every listed tag must be
                       present, a leading '-' excludes (e.g. --tags c89,-needs-cpp)
      --min-pass N     exit 1 unless at least N tests pass (the CI ratchet);
                       without it, any failure exits 1
      -v, --verbose    print PASS/FAIL per test
      --timeout N      per-process timeout in seconds (default 10)
      --no-build       skip the implicit build
      --cc89 PATH      use this cc89 binary instead of building/locating one
      --build-dir DIR  cmake build directory (default build-docker)
      --jobs N         build parallelism (default: os.cpu_count())

Exit codes: 0 ok, 1 failures/below floor, 2 argument or environment error.
"""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
import tempfile
from collections import Counter
from pathlib import Path

from tt import REPO_ROOT, ensure_built

SUITE_URL = "https://github.com/c-testsuite/c-testsuite.git"
SUITE_COMMIT = "5c7275656d751de0e68b2d340a95b5681858ed07"
SUITE_DIR = REPO_ROOT / "tests" / "c-testsuite"
SINGLE_EXEC = SUITE_DIR / "tests" / "single-exec"

# Strip file:line:col prefixes and collapse quoted names so the same missing
# feature buckets together regardless of which test tripped it.
_LOC_RE = re.compile(r"^\S+:\d+:\d+:\s*")
_QUOTED_RE = re.compile(r"'[^']*'")


# --------------------------------------------------------------------------- #
# suite checkout
# --------------------------------------------------------------------------- #
def ensure_suite() -> None:
    if SINGLE_EXEC.is_dir():
        head = subprocess.run(
            ["git", "-C", str(SUITE_DIR), "rev-parse", "HEAD"],
            capture_output=True, text=True,
        ).stdout.strip()
        if head != SUITE_COMMIT:
            print(f"ctest: warning: {SUITE_DIR} is at {head[:12]}, "
                  f"expected {SUITE_COMMIT[:12]} (results may not be comparable)")
        return
    print(f"ctest: cloning c-testsuite into {SUITE_DIR} ...")
    SUITE_DIR.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["git", "clone", "--quiet", SUITE_URL, str(SUITE_DIR)], check=True)
    subprocess.run(
        ["git", "-C", str(SUITE_DIR), "checkout", "--quiet", SUITE_COMMIT], check=True
    )


# --------------------------------------------------------------------------- #
# per-test pieces
# --------------------------------------------------------------------------- #
def tags_of(test: Path) -> set[str]:
    tags_file = test.parent / (test.name + ".tags")
    return set(tags_file.read_text().split()) if tags_file.exists() else set()


def tag_filter_ok(tags: set[str], spec: str | None) -> bool:
    if not spec:
        return True
    for want in filter(None, spec.split(",")):
        if want.startswith("-"):
            if want[1:] in tags:
                return False
        elif want not in tags:
            return False
    return True


def first_diagnostic(text: str) -> str:
    for line in text.splitlines():
        if "error" in line:
            return _QUOTED_RE.sub("'_'", _LOC_RE.sub("", line).strip())
    return "(no diagnostic)"


def run_one(cc89: Path, test: Path, exe: Path, timeout: int, opt: list[str]) -> tuple[str, str]:
    """Compile, run, diff. Returns (category, detail); 'pass' means passed."""
    try:
        comp = subprocess.run(
            [str(cc89), *opt, str(test), "-o", str(exe)],
            capture_output=True, text=True, timeout=timeout,
        )
    except subprocess.TimeoutExpired:
        return "timeout", "compile"
    if comp.returncode < 0:
        return "compiler-crash", f"signal={-comp.returncode}"
    if "AddressSanitizer" in comp.stderr or "UndefinedBehaviorSanitizer" in comp.stderr:
        return "sanitizer-error", first_diagnostic(comp.stderr)
    if comp.returncode != 0 or not exe.exists():
        return "compile-error", first_diagnostic(comp.stderr + comp.stdout)

    try:
        prog = subprocess.run(
            [str(exe)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            timeout=timeout,
        )
    except subprocess.TimeoutExpired:
        return "timeout", "run"
    if prog.returncode != 0:
        return "bad-exit", f"exit={prog.returncode}"

    expected = (test.parent / (test.name + ".expected")).read_bytes()
    if prog.stdout != expected:
        return "output-diff", ""
    return "pass", ""


# --------------------------------------------------------------------------- #
# sweep + report
# --------------------------------------------------------------------------- #
def sweep(cc89: Path, tests: list[Path], timeout: int, verbose: bool, opt: list[str]):
    counts: Counter[str] = Counter()
    passed: list[str] = []
    failures: list[tuple[str, str, str]] = []  # (test, category, detail)
    with tempfile.TemporaryDirectory(prefix="cc89-ctest-") as tmp:
        for test in tests:
            category, detail = run_one(cc89, test, Path(tmp) / test.stem, timeout, opt)
            counts[category] += 1
            if category == "pass":
                passed.append(test.name)
            else:
                failures.append((test.name, category, detail))
            if verbose:
                tail = f"  [{category}] {detail}".rstrip() if category != "pass" else ""
                print(f"{'PASS' if category == 'pass' else 'FAIL'} {test.name}{tail}")
    return counts, passed, failures


def report(counts: Counter, failures: list[tuple[str, str, str]], total: int) -> None:
    print(f"\nc-testsuite single-exec: {counts['pass']}/{total} pass")
    for category, n in counts.most_common():
        if category != "pass":
            print(f"  {category:14} {n}")

    buckets = Counter(d for _, c, d in failures if c == "compile-error")
    if buckets:
        print("\ncompile-error buckets:")
        for diag, n in buckets.most_common():
            print(f"  {n:3}  {diag}")

    other = [(t, c, d) for t, c, d in failures if c != "compile-error"]
    if other:
        print("\nnon-compile failures:")
        for test, category, detail in other:
            print(f"  {test}  {category}  {detail}".rstrip())


# --------------------------------------------------------------------------- #
# main
# --------------------------------------------------------------------------- #
def main() -> int:
    ap = argparse.ArgumentParser(add_help=True)
    ap.add_argument("--tags")
    ap.add_argument("--min-pass", type=int)
    ap.add_argument("--opt", default="", help="extra flags passed to cc89 (e.g. -O2)")
    ap.add_argument("--manifest", help="fail if any test listed in this file regresses")
    ap.add_argument("--write-manifest", help="write sorted list of passing tests to this file")
    ap.add_argument("-v", "--verbose", action="store_true")
    ap.add_argument("--timeout", type=int, default=10)
    ap.add_argument("--no-build", action="store_true")
    ap.add_argument("--cc89")
    ap.add_argument("--build-dir")
    ap.add_argument("--jobs", type=int)
    args = ap.parse_args()

    ensure_suite()
    cc89 = ensure_built(args)
    opt = (args.opt or "").split()

    tests = [t for t in sorted(SINGLE_EXEC.glob("*.c"))
             if tag_filter_ok(tags_of(t), args.tags)]
    if not tests:
        print("ctest: no tests match the tag filter", file=sys.stderr)
        return 2

    counts, passed, failures = sweep(cc89, tests, args.timeout, args.verbose, opt)
    report(counts, failures, len(tests))

    if args.write_manifest:
        Path(args.write_manifest).write_text("\n".join(sorted(passed)) + "\n")
        print(f"\nctest: wrote {len(passed)} passing tests to {args.write_manifest}")

    if counts["compiler-crash"] or counts["sanitizer-error"]:
        print("\nctest: FAIL: compiler crashed or triggered sanitizer error")
        return 1

    if args.manifest:
        expected = {
            ln.strip()
            for ln in Path(args.manifest).read_text().splitlines()
            if ln.strip() and not ln.strip().startswith("#")
        }
        regressed = sorted(expected - set(passed))
        if regressed:
            print(f"\nctest: MANIFEST REGRESSION ({len(regressed)} tests broke):")
            for name in regressed:
                print(f"  {name}")
            return 1
        print(f"\nctest: manifest ok (all {len(expected)} pinned tests passed)")

    if args.min_pass is not None:
        if counts["pass"] < args.min_pass:
            print(f"\nctest: RATCHET FAIL: {counts['pass']} < floor {args.min_pass}")
            return 1
        print(f"\nctest: ratchet ok ({counts['pass']} >= floor {args.min_pass})")
        return 0
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
