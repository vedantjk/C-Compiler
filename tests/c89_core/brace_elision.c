/* Issue #3 regression: C89 3.5.7 brace elision, static and automatic. */

struct S { int a; int b; };

int ga[2][2] = {1, 2, 3, 4};
int gb[2][2] = {{1}, 2, 3};
struct S sga[2] = {1, 2, 3, 4};
static int sgc[2][2] = {1, 2, 3};
char ss[4] = {"hi"};

int main(void)
{
    int a[2][2] = {1, 2, 3, 4};
    int b[2][2] = {{1}, 2, 3};
    struct S s[2] = {1, 2, 3, 4};
    static int c[2][2] = {1, 2, 3, 4};
    char t[4] = {"hi"};
    return a[1][1] + b[0][0] + s[1].b + c[1][0] + t[0]
           + ga[0][0] + gb[1][0] + sga[1].a + sgc[0][1] + ss[1];
}