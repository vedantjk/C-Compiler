/* Differential preprocessor torture test: cc89 -E vs host cc -E -P. */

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

/* Stringification and indirect stringification. */
#define STR(x) #x
#define XSTR(x) STR(x)

/* Token pasting and rescanning. */
#define CAT(a, b) a ## b
#define XCAT(a, b) CAT(a, b)
#define ITEM_10 777

/* Variadic macros. */
#define WRAP(fn, ...) fn(__VA_ARGS__)

/* Indirect object -> function-like macro invocation. */
#define CALL_MUL MUL

/* Conditional arithmetic & defined(). */
#if defined(A) && !defined(UNDEF_SYM) && (A * 2 == 20) && (0 || (1 && 3))
#define COND_OK 1
#elif 1 / 0
#error unreachable elif
#else
#error unreachable else
#endif

#if (0 ? (1 / 0) : 9) == 9 && (-1 < 1U) == 0 && (0x10 == 16) && ('A' == 65)
#define EXPR_OK 1
#endif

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
char *t_str1 = STR(A);
char *t_str2 = XSTR(A);
char *t_str3 = STR(hello   world);
int t_paste1 = CAT(foo, bar);
int t_paste2 = XCAT(ITEM_, A);
int t_va = WRAP(add3, 1, 2, 3);
int t_cond = COND_OK + EXPR_OK;
int t_id = ID(ID(5));
