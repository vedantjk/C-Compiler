#!/usr/bin/env python3
"""check_unsigned_asm.py — Issue #3 codegen regression check.

Runs `cc89 --codegen` on unsigned_ops.c and asserts the emitted assembly uses
logical shifts (shrl/shrq) for unsigned right shifts and unsigned division
(divl), and never an arithmetic shift (sarl/sarq). Usage:

    check_unsigned_asm.py <path-to-cc89>
"""
import subprocess
import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} <cc89>", file=sys.stderr)
        return 2
    cc89, src = sys.argv[1], Path(__file__).resolve().parent / "unsigned_ops.c"
    proc = subprocess.run([cc89, "--codegen", str(src)],
                          capture_output=True, text=True, timeout=30)
    if proc.returncode != 0:
        print(proc.stderr, file=sys.stderr)
        print("FAIL: cc89 --codegen exited with " + str(proc.returncode))
        return 1
    asm = proc.stdout
    failed = False
    for want in ("shrl", "shrq", "divl"):
        if want not in asm:
            print(f"FAIL: expected '{want}' in the emitted assembly")
            failed = True
    for unwanted in ("sarl", "sarq"):
        if unwanted in asm:
            print(f"FAIL: unexpected '{unwanted}' (arithmetic shift) for unsigned ops")
            failed = True
    # Issue #24: movl must never pair with a 64-bit register name (%rax/%rsi/...).
    for line in asm.splitlines():
        s = line.strip()
        if s.startswith("movl"):
            for r64 in ("%rax", "%rbx", "%rcx", "%rdx", "%rsi", "%rdi"):
                if r64 in s:
                    print(f"FAIL: illegal 64-bit register '{r64}' in movl: {s}")
                    failed = True
    if failed:
        return 1
    print("PASS: unsigned shifts use shrl/shrq and division uses divl")
    return 0


if __name__ == "__main__":
    sys.exit(main())