/* Issue #3 regression: unsigned shifts, division, modulo, comparisons.
 * Codegen must use logical shifts (shrl/shrq) and unsigned division (divl),
 * never arithmetic shifts (sarl/sarq) for these functions. */

unsigned int shru_imm(unsigned int x) { return x >> 3; }
unsigned int shru_var(unsigned int x, int c) { return x >> c; }
unsigned long shrul_imm(unsigned long x) { return x >> 3; }
unsigned long shrul_var(unsigned long x, long c) { return x >> c; }
unsigned int shru_char(unsigned int x, char c) { return x >> c; }
unsigned int shru_longcount(unsigned int x, long c) { return x >> c; }

int divu(int x, unsigned int y) { return x / y; }
unsigned int modu(unsigned int x, unsigned int y) { return x % y; }
unsigned int divuu(unsigned int x, unsigned int y) { return x / y; }

int cmpu_lt(unsigned int x, unsigned int y) { return x < y; }
int cmpu_ge(unsigned int x, unsigned int y) { return x >= y; }
unsigned int cmpu_max(unsigned int x, unsigned int y) { return x > y ? x : y; }

int main(void)
{
    return (int)shru_imm(8u) + (int)shru_var(8u, 2) + (int)shrul_imm(8ul)
           + (int)shrul_var(8ul, 2L) + (int)shru_char(8u, (char)1)
           + (int)shru_longcount(8u, 2L) + divu(7, 2) + (int)modu(7u, 2u)
           + (int)divuu(7u, 2u) + cmpu_lt(1u, 2u) + cmpu_ge(2u, 1u)
           + (int)cmpu_max(3u, 1u);
}