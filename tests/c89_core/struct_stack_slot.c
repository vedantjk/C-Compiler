/* Issue #15 regression: brace-initialized automatic structs must get their own
 * stack slot sized/aligned from the struct classification, never overlapping an
 * adjacent local. c-testsuite 00208.c: in f1char/f1int the zero-fill of struct
 * q's second eightbyte (movq $0, q+8) used to clobber char s[0] because every
 * reference to a brace-initialized struct is a TackyCopyToOffset store that
 * carried no self-typing facts, so codegen sized the slot from one 8-byte access.
 * check_struct_stack_asm.py asserts the emitted slot bases do not overlap. */

struct wchar { char *data; char mem[1]; };
struct wint  { char *data; int mem[1]; };
struct padded { char c; int i; char d; };       /* internal padding: 12 bytes */
struct outer  { struct padded inner; char t; }; /* nested struct: 16 bytes */

/* 00208.c f1char/f1int: char s[9] at -9..-1, struct wchar/wint (size 16,
 * align 8) must sit fully below it. */
int f1char(void)
{
    char s[9] = "nonono";
    struct wchar q = {"bugs"};
    return !s[0];
}

int f1int(void)
{
    char s[9] = "nonono";
    struct wint q = {"bugs"};
    return !s[0];
}

/* Odd-size char array + brace struct + odd-size char array + scalars: every
 * slot must be distinct. */
int f2(int i, long l)
{
    char a[7] = "abcdef";
    struct padded p = {'x', 7, 'y'};
    char b[5] = "abc";
    int n = 0;
    int m = 3;
    if (a[0] == 'a') n += 1;
    if (p.i == 7) n += 2;
    if (b[0] == 'a') n += 4;
    return n + m + i + (int)l;
}

/* Nested/padded struct initialized by a brace list: the nested member stores
 * must land inside the one slot. */
int f3(void)
{
    struct outer o = {{'z', 9, 'w'}, '!'};
    char s[3] = "hi";
    if (o.inner.i != 9) return 1;
    if (o.t != '!') return 2;
    return s[0];
}

/* Struct copy-initialized from another struct, adjacent to an odd-size array. */
int f4(void)
{
    char s[7] = "xyzxyz";
    struct padded p = {'a', 1, 'b'};
    struct padded r = p;
    if (r.d != 'b') return 1;
    return s[0] + p.i;
}

int main(void)
{
    if (f1char() != 0) return 1;
    if (f1int() != 0) return 2;
    if (f2(5, 6L) != 21) return 3;
    if (f3() != 'h') return 4;
    if (f4() != 'x' + 1) return 5;
    return 0;
}