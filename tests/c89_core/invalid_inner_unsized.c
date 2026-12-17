/* Invalid: an omitted *inner* dimension (element type int[] is incomplete). */
int m[2][];
int main(void)
{
    return m[0][0];
}