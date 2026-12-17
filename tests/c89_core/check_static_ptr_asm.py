#!/usr/bin/env python3
"""check_static_ptr_asm.py — Issue #14 codegen regression check.

Runs `cc89 --codegen` on static_ptr_init.c and asserts every static pointer
initializer folds to a label-based `.quad` image: `.quad <label>` for a plain
address and `.quad <label>+<offset>` / `.quad <label>-<offset>` for constant
byte offsets (&a[2], a + 1, &s.n, ...). A pointer that fell through to integer
zero-initialization would emit `.quad 0` instead — exactly the c-testsuite
00045.c segfault this issue fixes. Usage:

    check_static_ptr_asm.py <path-to-cc89>
"""
import re
import subprocess
import sys
from pathlib import Path


def pointer_images(asm):
    """Map each static object's asm label to its .quad initializer values.

    Only the .data/.bss sections are scanned; .rodata string constants and
    .text labels are ignored. Values keep their `.quad` operand text, e.g.
    "x", "a+8", ".Lstr.1".
    """
    images = {}
    current = None
    in_data = False
    for raw in asm.splitlines():
        ln = raw.strip()
        if ln in (".data", ".bss"):
            in_data = True
            continue
        if ln.startswith(".section") or ln == ".text":
            in_data = False
            continue
        if not in_data:
            continue
        if ln.endswith(":"):
            current = ln[:-1]
            images.setdefault(current, [])
        elif ln.startswith(".quad ") and current is not None:
            images[current].append(ln[len(".quad "):])
    return images


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} <cc89>", file=sys.stderr)
        return 2
    cc89, src = sys.argv[1], Path(__file__).resolve().parent / "static_ptr_init.c"
    proc = subprocess.run([cc89, "--codegen", str(src)],
                          capture_output=True, text=True, timeout=30)
    if proc.returncode != 0:
        print(proc.stderr, file=sys.stderr)
        print("FAIL: cc89 --codegen exited with " + str(proc.returncode))
        return 1

    images = pointer_images(proc.stdout)
    failed = False

    def check(var, *expected):
        nonlocal failed
        got = images.get(var)
        if got is None:
            print(f"FAIL: no static image emitted for '{var}'")
            failed = True
        elif got != list(expected):
            print(f"FAIL: '{var}' image is {got}, expected {list(expected)}")
            failed = True

    # &var / decayed static array / void* / pointer cast / &q / &s.m (offset 0).
    check("p1", "x")     # int *p1 = &x;
    check("p2", "a")     # int *p2 = a;        (decayed array)
    check("p6", "s")     # int *p6 = &s.m;     (member at offset 0)
    check("p8", "x")     # void *p8 = &x;
    check("p9", "x")     # char *p9 = (char *)&x;
    check("p10", "q")    # int **p10 = &q;
    check("q", "x")      # int *q = &x;
    # Constant byte offsets on static addresses.
    check("p3", "a+8")   # int *p3 = &a[2];
    check("p4", "a+4")   # int *p4 = a + 1;
    check("p5", "x+4")   # int *p5 = &x + 1;
    check("p7", "s+8")   # long *p7 = &s.n;
    # Pointer members/elements inside static aggregates.
    check("ap", "x", "a+4")   # int *ap[2] = {&x, &a[1]};
    check("sp", "x")          # struct P sp = {&x};
    # Static-local pointers use the mangled static labels.
    check("pz.1", "z.1")      # static int *pz = &z;
    check("pa.1", "a+4")      # static int *pa = &a[1];
    check("ps.1", "s+8")      # static long *ps = &s.n;
    # The string-literal decay path must still intern to a labeled constant.
    sp1 = images.get("sp1")
    if not sp1 or not re.fullmatch(r"\.Lstr\.\d+", sp1[0]):
        print(f"FAIL: 'sp1' should point at an interned string label, got {sp1}")
        failed = True

    if failed:
        return 1
    print("PASS: static pointer initializers emit .quad <label>[+/-<offset>]")
    return 0


if __name__ == "__main__":
    sys.exit(main())