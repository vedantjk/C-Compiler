/* Invalid: a local array with an unsized dimension has no known extent. */
int main(void)
{
    int a[];
    return a[0];
}