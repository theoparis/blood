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

typedef struct {
    uint32_t *dist;
    uint32_t *heap_d;
    uint32_t *heap_n;
    uint64_t heap_size;
} DijkstraState;

static void heap_push(DijkstraState *st, uint32_t d, uint32_t node) {
    uint64_t i = st->heap_size++;
    while (i > 0) {
        uint64_t parent = (i - 1u) >> 1;
        if (st->heap_d[parent] <= d) {
            break;
        }
        st->heap_d[i] = st->heap_d[parent];
        st->heap_n[i] = st->heap_n[parent];
        i = parent;
    }
    st->heap_d[i] = d;
    st->heap_n[i] = node;
}

static uint32_t heap_pop(DijkstraState *st, uint32_t *node_out) {
    uint64_t n = --st->heap_size;
    uint32_t top_d = st->heap_d[0];
    *node_out = st->heap_n[0];
    if (n == 0) {
        return top_d;
    }
    uint32_t last_d = st->heap_d[n];
    uint32_t last_n = st->heap_n[n];
    uint64_t i = 0;
    for (;;) {
        uint64_t left = i * 2u + 1u;
        if (left >= n) {
            break;
        }
        uint64_t right = left + 1u;
        uint64_t best = left;
        if (right < n && st->heap_d[right] < st->heap_d[left]) {
            best = right;
        }
        if (last_d <= st->heap_d[best]) {
            break;
        }
        st->heap_d[i] = st->heap_d[best];
        st->heap_n[i] = st->heap_n[best];
        i = best;
    }
    st->heap_d[i] = last_d;
    st->heap_n[i] = last_n;
    return top_d;
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    uint64_t n = small ? 2048u : 16384u;
    uint64_t reps = small ? 2u : 64u;
    uint64_t edge_per = 5u;
    uint64_t m = n * edge_per;
    uint64_t *start = (uint64_t *)malloc((size_t)(n + 1u) * sizeof(uint64_t));
    uint32_t *to = (uint32_t *)malloc((size_t)m * sizeof(uint32_t));
    uint32_t *weight = (uint32_t *)malloc((size_t)m * sizeof(uint32_t));
    uint32_t *dist = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
    uint64_t cap = m + n + 16u;
    uint32_t *heap_d = (uint32_t *)malloc((size_t)cap * sizeof(uint32_t));
    uint32_t *heap_n = (uint32_t *)malloc((size_t)cap * sizeof(uint32_t));
    if (!start || !to || !weight || !dist || !heap_d || !heap_n) {
        free(start); free(to); free(weight); free(dist); free(heap_d); free(heap_n);
        return 1;
    }
    uint64_t seed = 0x3141592653589793ULL;
    for (uint64_t i = 0; i < n; i++) {
        start[i] = i * edge_per;
        for (uint64_t e = 0; e < edge_per; e++) {
            uint64_t r1 = splitmix64(&seed);
            uint64_t r2 = splitmix64(&seed);
            uint64_t target = r1 % n;
            if (target == i) {
                target = (target + 1u) % n;
            }
            to[i * edge_per + e] = (uint32_t)target;
            weight[i * edge_per + e] = (uint32_t)(1u + (r2 % 997u));
        }
    }
    start[n] = m;
    DijkstraState st = { dist, heap_d, heap_n, 0 };
    uint64_t hash = 14695981039346656037ULL;
    for (uint64_t rep = 0; rep < reps; rep++) {
        memset(dist, 0xFF, (size_t)n * sizeof(uint32_t));
        st.heap_size = 0;
        uint64_t src = (rep * 131u + 7u) % n;
        dist[src] = 0;
        heap_push(&st, 0, (uint32_t)src);
        while (st.heap_size > 0) {
            uint32_t u = 0;
            uint32_t d = heap_pop(&st, &u);
            if (d != dist[u]) {
                continue;
            }
            for (uint64_t e = start[u]; e < start[u + 1u]; e++) {
                uint32_t v = to[e];
                uint32_t nd = d + weight[e];
                if (nd < dist[v]) {
                    dist[v] = nd;
                    heap_push(&st, nd, v);
                }
            }
        }
        uint64_t sum = 0;
        for (uint64_t i = 0; i < n; i++) {
            sum += dist[i];
        }
        hash ^= sum;
        hash *= 1099511628211ULL;
        hash ^= dist[(src + 17u) % n];
        hash *= 1099511628211ULL;
    }
    free(start); free(to); free(weight); free(dist); free(heap_d); free(heap_n);
    printf("%016llx\n", (unsigned long long)hash);
    return 0;
}
