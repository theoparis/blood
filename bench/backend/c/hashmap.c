#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t mix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

static uint64_t hm_find_slot(const uint64_t *keys, const uint8_t *state, uint64_t mask, uint64_t key, int *found) {
    uint64_t i = mix64(key) & mask;
    uint64_t first_del = mask + 1;
    *found = 0;
    for (;;) {
        uint8_t s = state[i];
        if (s == 0) {
            return (first_del <= mask) ? first_del : i;
        }
        if (s == 2) {
            if (first_del > mask) {
                first_del = i;
            }
        } else if (keys[i] == key) {
            *found = 1;
            return i;
        }
        i = (i + 1) & mask;
    }
}

static void hm_insert(uint64_t *keys, uint64_t *vals, uint8_t *state, uint64_t mask, uint64_t key, uint64_t val) {
    int found = 0;
    uint64_t slot = hm_find_slot(keys, state, mask, key, &found);
    keys[slot] = key;
    vals[slot] = val;
    if (!found) {
        state[slot] = 1;
    }
}

static void hm_delete(uint64_t *keys, const uint8_t *state, uint64_t mask, uint64_t key) {
    int found = 0;
    uint64_t slot = hm_find_slot(keys, state, mask, key, &found);
    if (found) {
        ((uint8_t *)state)[slot] = 2;
    }
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    uint64_t n = small ? 10000u : 500000u;
    uint64_t cap = 16u;
    while (cap < n * 2u) {
        cap <<= 1;
    }
    uint64_t mask = cap - 1u;
    uint64_t *keys = (uint64_t *)malloc((size_t)cap * sizeof(uint64_t));
    uint64_t *vals = (uint64_t *)malloc((size_t)cap * sizeof(uint64_t));
    uint8_t *state = (uint8_t *)malloc((size_t)cap);
    if (!keys || !vals || !state) {
        free(keys);
        free(vals);
        free(state);
        return 1;
    }
    memset(keys, 0, (size_t)cap * sizeof(uint64_t));
    memset(vals, 0, (size_t)cap * sizeof(uint64_t));
    memset(state, 0, (size_t)cap);

    uint64_t checksum = 14695981039346656037ULL;
    uint64_t seed = 0x243F6A8885A308D3ULL;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t v = mix64(i ^ seed);
        hm_insert(keys, vals, state, mask, i, v);
        checksum ^= v;
        checksum *= 1099511628211ULL;
    }
    for (uint64_t r = 0; r < 32u; r++) {
        uint64_t delta = r * 97u;
        for (uint64_t i = 0; i < n; i++) {
            uint64_t k = i + delta;
            if (k >= n) {
                k -= n;
            }
            int found = 0;
            uint64_t slot = hm_find_slot(keys, state, mask, k, &found);
            checksum ^= found ? (vals[slot] + r) : 0xDEADBEEFCAFEBABEULL;
            checksum *= 1099511628211ULL;
        }
    }
    for (uint64_t i = 0; i < n; i += 7u) {
        hm_delete(keys, state, mask, i);
    }
    for (uint64_t i = 0; i < n; i += 7u) {
        int found = 0;
        hm_find_slot(keys, state, mask, i, &found);
        checksum = checksum * 1099511628211ULL ^ (uint64_t)(found ? 1u : 0u);
    }
    for (uint64_t i = 0; i < n; i += 7u) {
        hm_insert(keys, vals, state, mask, i, mix64(i ^ seed ^ 0x5555555555555555ULL));
    }
    for (uint64_t i = 0; i < n; i++) {
        int found = 0;
        uint64_t slot = hm_find_slot(keys, state, mask, i, &found);
        if (found) {
            checksum ^= vals[slot];
            checksum *= 1099511628211ULL;
        }
    }
    free(keys);
    free(vals);
    free(state);
    printf("%016llx\n", (unsigned long long)checksum);
    return 0;
}
