#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    size_t n = small ? 200u : 2000u;
    char *a = (char *)malloc(n);
    char *b = (char *)malloc(n);
    uint32_t *prev = (uint32_t *)malloc((n + 1u) * sizeof(uint32_t));
    uint32_t *cur = (uint32_t *)malloc((n + 1u) * sizeof(uint32_t));
    if (!a || !b || !prev || !cur) {
        free(a);
        free(b);
        free(prev);
        free(cur);
        return 1;
    }
    const char alphabet[4] = {'A', 'C', 'G', 'T'};
    uint32_t x = 0x1234ABCDu;
    for (size_t i = 0; i < n; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        a[i] = alphabet[x & 3u];
    }
    for (size_t i = 0; i < n; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        b[i] = alphabet[x & 3u];
    }
    for (size_t j = 0; j <= n; j++) {
        prev[j] = (uint32_t)j;
    }
    for (size_t i = 1; i <= n; i++) {
        cur[0] = (uint32_t)i;
        uint8_t ai = (uint8_t)a[i - 1u];
        for (size_t j = 1; j <= n; j++) {
            uint32_t cost = (ai == (uint8_t)b[j - 1u]) ? 0u : 1u;
            uint32_t del = prev[j] + 1u;
            uint32_t ins = cur[j - 1u] + 1u;
            uint32_t sub = prev[j - 1u] + cost;
            uint32_t m = del < ins ? del : ins;
            if (sub < m) {
                m = sub;
            }
            cur[j] = m;
        }
        uint32_t *tmp = prev;
        prev = cur;
        cur = tmp;
    }
    uint32_t dist = prev[n];
    printf("%u\n", dist);
    free(a);
    free(b);
    free(prev);
    free(cur);
    return 0;
}
