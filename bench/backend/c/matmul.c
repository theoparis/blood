#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    int n = small ? 64 : 256;
    size_t count = (size_t)n * (size_t)n;
    double *a = (double *)malloc(count * sizeof(double));
    double *b = (double *)malloc(count * sizeof(double));
    double *c = (double *)calloc(count, sizeof(double));
    if (!a || !b || !c) {
        free(a);
        free(b);
        free(c);
        return 1;
    }
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) {
            size_t idx = (size_t)i * (size_t)n + (size_t)j;
            uint32_t va = (uint32_t)(i * 131 + j * 17 + 3) % 1000u;
            uint32_t vb = (uint32_t)(i * 97 + j * 53 + 7) % 1000u;
            a[idx] = (double)va / 1000.0;
            b[idx] = (double)vb / 1000.0;
        }
    }
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < n; k++) {
            double aik = a[(size_t)i * (size_t)n + (size_t)k];
            for (int j = 0; j < n; j++) {
                c[(size_t)i * (size_t)n + (size_t)j] += aik * b[(size_t)k * (size_t)n + (size_t)j];
            }
        }
    }
    double sum = 0.0;
    for (size_t i = 0; i < count; i++) {
        sum += c[i];
    }
    uint64_t bits = 0;
    memcpy(&bits, &sum, sizeof(bits));
    printf("%.9f 0x%016llx\n", sum, (unsigned long long)bits);
    free(a);
    free(b);
    free(c);
    return 0;
}
