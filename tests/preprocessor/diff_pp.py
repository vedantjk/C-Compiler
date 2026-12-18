#!/usr/bin/env python3
"""diff_pp.py — Differential preprocessor test: cc89 -E vs host cc -E -P.

Runs tests/preprocessor/torture.c through both `cc89 -E` and the host C
compiler's preprocessor (`gcc -E -P -std=c99 -undef` or `clang -E -P -std=c99
-undef`) and compares their C preprocessing token sequences for exact equality.

Usage:
    diff_pp.py <path-to-cc89>
"""
import re
import shutil
import subprocess
import sys
from pathlib import Path

# Match C preprocessing tokens: prefixed/plain string & char literals,
# identifiers, numbers, 3/2/1-char punctuators.
PP_TOKEN_RE = re.compile(
    r"""
      (?:u8|[LuU])?"(?:\\.|[^"\\])*"
    | (?:u8|[LuU])?'(?:\\.|[^'\\])*'
    | [A-Za-z_][A-Za-z0-9_]*
    | (?:\d+(?:\.\d*)?|\.\d+)(?:[eEpP][+-]?\d+)?[A-Za-z0-9_]*
    | \.\.\.|<<=|>>=|\#\#|->|\+\+|--|<<|>>|<=|>=|==|!=|&&|\|\||[+\-*/%&^|]=
    | [()\[\]{}.,;?:~+\-*/%&|^!=<>\#]
    | \S
    """,
    re.VERBOSE,
)


def tokenize(text: str) -> list[str]:
    return PP_TOKEN_RE.findall(text)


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
    ours = subprocess.run([cc89, "-E", "-std=c99", str(src)], capture_output=True, text=True, timeout=15)
    if ours.returncode != 0:
        print(f"FAIL: cc89 -E exited {ours.returncode}:\n{ours.stderr}", file=sys.stderr)
        return 1

    ref = subprocess.run(
        [host_cc, "-E", "-P", "-std=c99", "-undef", str(src)],
        capture_output=True,
        text=True,
        timeout=15,
    )
    if ref.returncode != 0:
        print(f"FAIL: {host_cc} -E -P exited {ref.returncode}:\n{ref.stderr}", file=sys.stderr)
        return 1

    o_toks = tokenize(ours.stdout)
    r_toks = tokenize(ref.stdout)
    if o_toks != r_toks:
        print("FAIL: cc89 -E token stream differs from host preprocessor!", file=sys.stderr)
        for idx in range(max(len(o_toks), len(r_toks))):
            ot = o_toks[idx] if idx < len(o_toks) else "<EOF>"
            rt = r_toks[idx] if idx < len(r_toks) else "<EOF>"
            if ot != rt:
                print(f"First mismatch at token #{idx}: cc89={ot!r} vs host={rt!r}", file=sys.stderr)
                print("  cc89 context:", o_toks[max(0, idx - 5) : idx + 8], file=sys.stderr)
                print("  host context:", r_toks[max(0, idx - 5) : idx + 8], file=sys.stderr)
                break
        return 1

    print(f"PASS: cc89 -E matches {Path(host_cc).name} -E -P ({len(o_toks)} tokens)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
