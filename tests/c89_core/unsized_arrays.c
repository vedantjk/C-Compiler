/* Issue #3 regression: unsized (incomplete) array types. */

int a[] = {1, 2, 3};
static int sa[] = {1, 2};
extern int tbl[];
int tbl[3] = {1, 2, 3};
extern int ext_only[];
int ext_only[2] = {10, 20};
extern int unused_extern[];

int f(int a[], int m[][2]);

int g(void)
{
    char s[] = "hi";
    char s2[] = {"yo"};
    char *single_str_ptr[] = {"hello"};
    int m[][3] = {{1, 2, 3}, {4, 5, 6}};
    int m2[][3] = {1, 2, 3, 4};
    return s[0] + s2[1] + m[1][2] + m2[1][0] + ext_only[0] + single_str_ptr[0][1]
           + a[0] + sa[1] + tbl[2];
}

int main(void)
{
    int expected = 'h' + 'o' + 6 + 4 + 10 + 'e' + 1 + 2 + 3;
    return g() == expected ? 0 : 1;
}