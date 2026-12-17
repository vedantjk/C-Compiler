/* Invalid: more initializer elements than the aggregate can hold. */
int main(void)
{
    int a[2][2] = {1, 2, 3, 4, 5};
    return a[0][0];
}