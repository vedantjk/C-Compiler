/* Issue #14 regression: static pointer initializers with &var (address
 * constants). Every form must fold to a `.quad <label>[+/-<offset>]` image
 * instead of silently zero-initializing the pointer. */

int x = 5;
int a[3] = {1, 2, 3};
struct S { int m; long n; };
struct S s = {1, 2};
int *q = &x;

/* &var — plain address of a static object. */
int *p1 = &x;
/* Decayed static array designator. */
int *p2 = a;
/* &a[i] and a + i — constant element offsets, scaled by the element size. */
int *p3 = &a[2];
int *p4 = a + 1;
/* &x + 1 — constant offset on a static address. */
int *p5 = &x + 1;
/* &s.field — member byte offset inside a static struct. */
int *p6 = &s.m;
long *p7 = &s.n;
/* void * and pointer-to-pointer casts preserve the address. */
void *p8 = &x;
char *p9 = (char *)&x;
/* Address of a static pointer object itself, one level up. */
int **p10 = &q;
/* Pointer members/elements inside static aggregates. */
int *ap[2] = {&x, &a[1]};
struct P { int *m; };
struct P sp = {&x};
/* String-literal decay must keep working alongside the new forms. */
char *sp1 = "hi";

int main(void)
{
    static int z = 9;
    static int *pz = &z;     /* static local -> static local */
    static int *pa = &a[1];  /* constant offset into a static array */
    static long *ps = &s.n;  /* constant offset into a static struct */

    if (*p1 != 5) return 1;
    if (*p2 != 1) return 2;
    if (*p3 != 3) return 3;
    if (*p4 != 2) return 4;
    if (*p6 != 1) return 5;
    if (*p7 != 2) return 6;
    if (**p10 != 5) return 7;
    if (*ap[0] != 5) return 8;
    if (*ap[1] != 2) return 9;
    if (*sp.m != 5) return 10;
    if (sp1[0] != 'h') return 11;
    if (*pz != 9) return 12;
    if (*pa != 2) return 13;
    if (*ps != 2) return 14;
    return 0;
}