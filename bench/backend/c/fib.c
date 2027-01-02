#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint64_t fib(uint32_t n) {
    if (n < 2u) {
        return n;
    }
    return fib(n - 1u) + fib(n - 2u);
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    uint32_t n = small ? 20u : 38u;
    uint64_t r = fib(n);
    printf("%llu\n", (unsigned long long)r);
    return 0;
}
