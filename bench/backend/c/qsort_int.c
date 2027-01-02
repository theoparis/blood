#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void swap_i32(int32_t *a, uint64_t i, uint64_t j) {
    int32_t t = a[i];
    a[i] = a[j];
    a[j] = t;
}

static void insertion_sort(int32_t *a, uint64_t lo, uint64_t hi) {
    for (uint64_t i = lo + 1; i < hi; i++) {
        int32_t v = a[i];
        uint64_t j = i;
        while (j > lo && a[j - 1] > v) {
            a[j] = a[j - 1];
            j--;
        }
        a[j] = v;
    }
}

static void qsort_rec(int32_t *a, uint64_t lo, uint64_t hi) {
    while (hi - lo > 16u) {
        uint64_t mid = lo + (hi - lo) / 2u;
        if (a[mid] < a[lo]) {
            swap_i32(a, mid, lo);
        }
        if (a[hi - 1] < a[lo]) {
            swap_i32(a, hi - 1, lo);
        }
        if (a[hi - 1] < a[mid]) {
            swap_i32(a, hi - 1, mid);
        }
        int32_t pivot = a[mid];
        uint64_t i = lo;
        uint64_t j = hi - 1u;
        for (;;) {
            while (a[i] < pivot) {
                i++;
            }
            while (a[j] > pivot) {
                j--;
            }
            if (i >= j) {
                break;
            }
            swap_i32(a, i, j);
            i++;
            j--;
        }
        uint64_t left_hi = j + 1u;
        if (left_hi - lo < hi - left_hi) {
            qsort_rec(a, lo, left_hi);
            lo = left_hi;
        } else {
            qsort_rec(a, left_hi, hi);
            hi = left_hi;
        }
    }
    insertion_sort(a, lo, hi);
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    uint64_t n = small ? 5000u : 500000u;
    int32_t *a = (int32_t *)malloc((size_t)n * sizeof(int32_t));
    if (!a) {
        return 1;
    }
    uint32_t x = 0x9E3779B9u;
    for (uint64_t i = 0; i < n; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        uint32_t u = x & 0x7FFFFFFFu;
        a[i] = (int32_t)u - 1073741824;
    }
    qsort_rec(a, 0, n);
    uint64_t h = 14695981039346656037ULL;
    for (uint64_t i = 0; i < n; i++) {
        h ^= (uint64_t)(uint32_t)a[i];
        h *= 1099511628211ULL;
    }
    free(a);
    printf("%016llx\n", (unsigned long long)h);
    return 0;
}
