#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void sift_down(uint32_t *a, uint64_t root, uint64_t end) {
    while (root * 2 + 1 <= end) {
        uint64_t child = root * 2 + 1;
        uint64_t swap_idx = root;
        if (a[swap_idx] < a[child]) {
            swap_idx = child;
        }
        if (child + 1 <= end && a[swap_idx] < a[child + 1]) {
            swap_idx = child + 1;
        }
        if (swap_idx == root) {
            return;
        }
        uint32_t t = a[root];
        a[root] = a[swap_idx];
        a[swap_idx] = t;
        root = swap_idx;
    }
}

static void heap_sort(uint32_t *a, uint64_t n) {
    if (n <= 1) {
        return;
    }
    uint64_t start = (n - 2) / 2;
    for (;;) {
        sift_down(a, start, n - 1);
        if (start == 0) {
            break;
        }
        start--;
    }
    uint64_t end = n - 1;
    while (end > 0) {
        uint32_t t = a[end];
        a[end] = a[0];
        a[0] = t;
        end--;
        sift_down(a, 0, end);
    }
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    uint64_t n = small ? 5000u : 500000u;
    uint32_t *a = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
    if (!a) {
        return 1;
    }
    uint32_t x = 2463534242u;
    for (uint64_t i = 0; i < n; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        a[i] = x;
    }
    heap_sort(a, n);
    uint64_t h = 14695981039346656037ULL;
    for (uint64_t i = 0; i < n; i++) {
        h ^= (uint64_t)a[i];
        h *= 1099511628211ULL;
    }
    free(a);
    printf("%016llx\n", (unsigned long long)h);
    return 0;
}
