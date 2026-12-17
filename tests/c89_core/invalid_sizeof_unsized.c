/* Invalid: sizeof on an incomplete (unsized) array type. */
extern int a[];
int main(void)
{
    return (int)sizeof(a);
}