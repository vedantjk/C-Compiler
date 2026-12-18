/* Differential preprocessor torture test: cc89 -E vs host cc -E -P -std=c99 -undef. */

#define A 10
#define B (A + 5)
#define MUL(x, y) ((x) * (y))
#define EMPTY() 42
#define ID(x) x

/* Self and mutual recursion (Prosser hide-sets). */
#define SELF SELF
#define MUT1 MUT2
#define MUT2 MUT1
#define REC(x) REC(x + 1)

/* Canonical Prosser hide-set intersection example. */
#define hf(a) a * hg
#define hg(a) hf(a)

/* Stringification and indirect stringification. */
#define STR(x) #x
#define XSTR(x) STR(x)

/* Token pasting, placemarkers, and rescanning. */
#define CAT(a, b) a ## b
#define XCAT(a, b) CAT(a, b)
#define ITEM_10 777

/* C99 §6.10.3.3 example: '##' from argument must not paste. */
#define hash_hash # ## #
#define mkstr(a) # a
#define in_between(a) mkstr(a)
#define join(c, d) in_between(c hash_hash d)

/* C99 §6.10.3.5 Example 3 (re-scanning and blue painting). */
#define x3 3
#define f3(a) f3(x3 * (a))
#undef x3
#define x3 2
#define g3 f3
#define z3 z3[0]
#define h3 g3(~
#define m3(a) a(w3)
#define w3 0, 1
#define t3(a) a
#define p3() int
#define q3(x) x
#define r3(x, y) x ## y
#define str3(x) # x

/* Variadic macros and empty variadic arguments. */
#define WRAP(fn, ...) fn(__VA_ARGS__)
#define VLOG(fmt, ...) printf(fmt, ## __VA_ARGS__)

/* Wide literal pasting. */
#define WIDE(s) L ## s

/* Indirect object -> function-like macro invocation. */
#define CALL_MUL MUL

/* Conditional arithmetic, defined(), and macro-produced defined(). */
#define IS_A defined(A)
#if IS_A && !defined(UNDEF_SYM) && (A * 2 == 20) && (0 || (1 && 3))
#define COND_OK 1
#elif 1 / 0
#error unreachable elif
#else
#error unreachable else
#endif

#if (0 ? (1 / 0) : 9) == 9 && (-1 < 1U) == 0 && (0x10 == 16) && ('A' == 65) && (L'a' == 97)
#define EXPR_OK 1
#endif

/* Multi-line block comment and #line tracking. */
/*
 * line 1
 * line 2
 */
#line 500
int line_a = __LINE__;
#line 600
int line_b = __LINE__;

/* Line splicing inside identifier and macro invocation. */
int splic\
ed = MUL(
    B,
    2
);

int t_empty = EMPTY();
int t_nested = MUL(MUL(2, 3), 4);
int t_indirect = CALL_MUL(3, 7);
int t_self = SELF;
int t_mut = MUT1;
int t_rec = REC(1);
int t_prosser = hf(2)(9);
char *t_str1 = STR(A);
char *t_str2 = XSTR(A);
char *t_str3 = STR(hello   world);
char t_hash_hash[] = join(x, y);
int t_paste1 = CAT(foo, bar);
int t_paste2 = XCAT(ITEM_, A);
int t_place1 = CAT(only, );
int t_place2 = CAT(, right);
int t_va1 = WRAP(add3, 1, 2, 3);
int t_va2 = VLOG("hi");
int t_va3 = VLOG("hi %d", 7);
int t_cond = COND_OK + EXPR_OK;
int t_id = ID(ID(5));
int *t_wide = WIDE("abc");

/* C99 §6.10.3.5 Example 3 expansions. */
int e3_a = f3(y + 1) + f3(f3(z3)) % t3(t3(g3)(0) + t3)(1);
int e3_b = g3(x3 + (3, 4) - w3) | h3 5) & m3(f3)^m3(m3);
p3() i3[q3()] = { q3(1), r3(2, 3), r3(4, ), r3(, 5), r3(, ) };
char c3[2][6] = { str3(hello), str3() };

/* CLI -DFOO check (inactive unless -DFOO is passed on the command line). */
#ifdef FOO
int cli_foo = FOO;
#endif
