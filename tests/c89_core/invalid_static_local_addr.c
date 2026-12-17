/* Invalid: the address of an automatic object is not an address constant,
 * so a static-duration pointer cannot be initialized from it. */
int main(void)
{
    int local = 5;
    static int *p = &local;
    return *p;
}