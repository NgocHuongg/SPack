#include <stdio.h>

int main(void)
{
    int a = 0, b = 1;
    for (int i = 0; i < 20; i++) {
        int t = a + b;
        a = b;
        b = t;
    }
    printf("demo OK: fib(20) = %d\n", a);
    return 0;
}
