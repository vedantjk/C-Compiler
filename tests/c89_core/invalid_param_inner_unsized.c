/* Invalid: a parameter with an omitted *inner* dimension. */
int f(int m[][])
{
    return m[0][0];
}