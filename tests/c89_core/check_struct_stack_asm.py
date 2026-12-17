#!/usr/bin/env python3
"""check_struct_stack_asm.py — Issue #15 codegen regression check.

Runs `cc89 --codegen` on struct_stack_slot.c and asserts the stack slots of the
locals in the c-testsuite 00208.c cases (f1char/f1int) do NOT overlap: the
char s[9] byte region and the brace-initialized struct q (16-byte slot) must be
disjoint. Before the fix, every reference to a brace-initialized struct was a
TackyCopyToOffset store carrying no self-typing facts, so codegen sized q's
slot from a single 8-byte access and the zero-fill at q+8 (movq $0, ...) wrote
into s[0]'s byte. Usage:

    check_struct_stack_asm.py <path-to-cc89>
"""
import re
import subprocess
import sys
from pathlib import Path

MEM_RE = re.compile(r"(-?\d+)\(%rbp\)")
MNEM_RE = re.compile(r"^mov([bzlq]+)\s")
WIDTH = {"b": 1, "l": 4, "q": 8}


def function_asm(asm):
    """Split .text into {function name: list of instruction lines}."""
    funcs = {}
    current = None
    for raw in asm.splitlines():
        ln = raw.strip()
        if ln.endswith(":") and not ln.startswith(".") and "(" not in ln:
            current = ln[:-1]
            funcs[current] = []
        elif current is not None and ln:
            funcs[current].append(ln)
    return funcs


def stack_accesses(lines):
    """(offset, width) for every direct N(%rbp) memory access."""
    acc = []
    for ln in lines:
        mm = MNEM_RE.match(ln)
        m = MEM_RE.search(ln)
        if not mm or not m:
            continue
        suffix = mm.group(1)
        # Width is that of the final store; ignore the multi-part movsbl etc.
        width = WIDTH.get(suffix[-1])
        if width is None:
            continue
        acc.append((int(m.group(1)), width))
    return acc


def check_disjoint(fn, acc, failed):
    """f1char/f1int: s is the byte-store object, q the struct (16-byte slot)."""
    byte_offs = [o for o, w in acc if w == 1]
    quad_offs = [o for o, w in acc if w == 8]
    if not byte_offs or not quad_offs:
        print(f"FAIL: {fn}: expected both byte and quadword stack accesses")
        return True
    s_base = min(byte_offs)          # s[0], the lowest byte of char s[9]
    s_top = s_base + 9               # s occupies [s_base, s_base+9)
    q_base = min(quad_offs)          # q's slot base
    q_top = q_base + 16              # struct wchar/wint: 16-byte slot
    if not (q_top <= s_base or s_top <= q_base):
        print(f"FAIL: {fn}: struct q slot [{q_base},{q_top}) overlaps "
              f"char s [{s_base},{s_top})")
        return True
    # Every quadword access of q must stay inside its 16-byte slot and clear of s.
    for off, w in [(o, ww) for o, ww in acc if ww == 8]:
        if off < q_base or off + w > q_top or (off < s_top and s_base < off + w):
            print(f"FAIL: {fn}: quadword access at {off}+{w} escapes q's slot "
                  f"[{q_base},{q_top}) or hits s")
            return True
    print(f"ok: {fn}: s=[{s_base},{s_top}) q=[{q_base},{q_top}) disjoint")
    return failed


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} <cc89>", file=sys.stderr)
        return 2
    cc89, src = sys.argv[1], Path(__file__).resolve().parent / "struct_stack_slot.c"
    proc = subprocess.run([cc89, "--codegen", str(src)],
                          capture_output=True, text=True, timeout=30)
    if proc.returncode != 0:
        print(proc.stderr, file=sys.stderr)
        print("FAIL: cc89 --codegen exited with " + str(proc.returncode))
        return 1

    funcs = function_asm(proc.stdout)
    failed = False
    for fn in ("f1char", "f1int"):
        if fn not in funcs:
            print(f"FAIL: no asm emitted for {fn}")
            failed = True
            continue
        failed = check_disjoint(fn, stack_accesses(funcs[fn]), failed)

    if failed:
        return 1
    print("PASS: brace-initialized struct stack slots never overlap neighbors")
    return 0


if __name__ == "__main__":
    sys.exit(main())