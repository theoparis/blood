#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t splitmix64(uint64_t *state) {
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static void radix_sort_u32(uint32_t *a, uint32_t *tmp, uint64_t n) {
    uint32_t *src = a;
    uint32_t *dst = tmp;
    for (unsigned pass = 0; pass < 4u; pass++) {
        unsigned shift = pass * 8u;
        uint64_t count[256];
        for (unsigned i = 0; i < 256u; i++) {
            count[i] = 0;
        }
        for (uint64_t i = 0; i < n; i++) {
            count[(src[i] >> shift) & 0xFFu]++;
        }
        uint64_t sum = 0;
        for (unsigned i = 0; i < 256u; i++) {
            uint64_t c = count[i];
            count[i] = sum;
            sum += c;
        }
        for (uint64_t i = 0; i < n; i++) {
            uint32_t v = src[i];
            unsigned b = (v >> shift) & 0xFFu;
            dst[count[b]++] = v;
        }
        uint32_t *swap = src;
        src = dst;
        dst = swap;
    }
    if (src != a) {
        memcpy(a, src, (size_t)n * sizeof(uint32_t));
    }
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    uint64_t n = small ? 4096u : 262144u;
    uint64_t reps = small ? 6u : 128u;
    uint32_t *a = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
    uint32_t *tmp = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
    if (!a || !tmp) {
        free(a);
        free(tmp);
        return 1;
    }
    uint64_t seed = 0x0F1E2D3C4B5A6978ULL;
    for (uint64_t i = 0; i < n; i++) {
        a[i] = (uint32_t)splitmix64(&seed);
    }
    uint64_t hash = 14695981039346656037ULL;
    for (uint64_t r = 0; r < reps; r++) {
        radix_sort_u32(a, tmp, n);
        for (uint64_t i = 0; i < n; i += 4u) {
            hash ^= a[i];
            hash *= 1099511628211ULL;
        }
        hash ^= a[n - 1u];
        hash *= 1099511628211ULL;
        for (uint64_t i = 0; i < n; i++) {
            a[i] ^= (uint32_t)splitmix64(&seed);
        }
    }
    free(a);
    free(tmp);
    printf("%016llx\n", (unsigned long long)hash);
    return 0;
}
