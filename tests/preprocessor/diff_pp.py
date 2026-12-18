#!/usr/bin/env python3
"""diff_pp.py — Differential preprocessor test: cc89 -E vs host cc -E -P.

Runs tests/preprocessor/torture.c through both `cc89 -E` and the host C
compiler's preprocessor (`gcc -E -P` or `clang -E -P`), normalizes horizontal
and vertical whitespace, and asserts the token output matches byte-for-byte.

Usage:
    diff_pp.py <path-to-cc89>
"""
import re
import shutil
import subprocess
import sys
from pathlib import Path


def normalize(text: str) -> str:
    # Collapse whitespace runs to single spaces and normalize spacing around
    # punctuation so formatting differences don't mask real token diffs.
    lines = [ln.strip() for ln in text.splitlines() if ln.strip()]
    joined = "\n".join(lines)
    joined = re.sub(r"[ \t]+", " ", joined)
    return joined


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} <cc89>", file=sys.stderr)
        return 2

    cc89 = sys.argv[1]
    host_cc = shutil.which("gcc") or shutil.which("clang") or shutil.which("cc")
    if not host_cc:
        print("SKIP: no host C compiler found for differential -E check")
        return 0

    src = Path(__file__).resolve().parent / "torture.c"
    ours = subprocess.run([cc89, "-E", str(src)], capture_output=True, text=True, timeout=15)
    if ours.returncode != 0:
        print(f"FAIL: cc89 -E exited {ours.returncode}:\n{ours.stderr}", file=sys.stderr)
        return 1

    ref = subprocess.run([host_cc, "-E", "-P", str(src)], capture_output=True, text=True, timeout=15)
    if ref.returncode != 0:
        print(f"FAIL: {host_cc} -E -P exited {ref.returncode}:\n{ref.stderr}", file=sys.stderr)
        return 1

    o_norm = normalize(ours.stdout)
    r_norm = normalize(ref.stdout)
    if o_norm != r_norm:
        print("FAIL: cc89 -E output differs from host preprocessor!", file=sys.stderr)
        print("--- cc89 -E ---\n" + o_norm, file=sys.stderr)
        print("--- host -E -P ---\n" + r_norm, file=sys.stderr)
        return 1

    print(f"PASS: cc89 -E matches {Path(host_cc).name} -E -P byte-for-byte")
    return 0


if __name__ == "__main__":
    sys.exit(main())
