#include <stdio.h>
#include <time.h>

int main(void)
{
    time_t t = time(NULL);
    struct tm *i = localtime(&t);
    char b[64] = {0};
    char c[16] = {0};
    size_t n = strftime(b, sizeof(b), "%A, %d de %B", i);
    size_t m = strftime(c, sizeof(c), "%H:%M", i);
    printf("n=%zu [%s] m=%zu [%s]\n", n, b, m, c);
    return 0;
}
