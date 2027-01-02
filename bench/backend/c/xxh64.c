#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t xxh_rotl64(uint64_t x, unsigned n) {
    return (x << n) | (x >> (64u - n));
}

static uint64_t xxh_read64(const uint8_t *p) {
    uint64_t v = 0;
    memcpy(&v, p, sizeof(v));
    return v;
}

static uint32_t xxh_read32(const uint8_t *p) {
    uint32_t v = 0;
    memcpy(&v, p, sizeof(v));
    return v;
}

static uint64_t xxh_round(uint64_t acc, uint64_t input) {
    acc += input * 14029467366897019727ULL;
    acc = xxh_rotl64(acc, 31);
    acc *= 11400714785074694791ULL;
    return acc;
}

static uint64_t xxh_merge(uint64_t acc, uint64_t val) {
    val = xxh_round(0ULL, val);
    acc ^= val;
    acc = acc * 11400714785074694791ULL + 9650029242287828579ULL;
    return acc;
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    size_t len = small ? (64u * 1024u) : (16u * 1024u * 1024u);
    uint8_t *buf = (uint8_t *)malloc(len);
    if (!buf) {
        return 1;
    }
    uint32_t x = 0xA5A5A5A5u;
    for (size_t i = 0; i < len; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        buf[i] = (uint8_t)x;
    }

    const uint64_t p1 = 11400714785074694791ULL;
    const uint64_t p2 = 14029467366897019727ULL;
    const uint64_t p3 = 1609587929392839161ULL;
    const uint64_t p4 = 9650029242287828579ULL;
    const uint64_t p5 = 2870177450012600261ULL;
    const uint8_t *p = buf;
    const uint8_t *end = buf + len;
    uint64_t h64;
    if (len >= 32u) {
        uint64_t v1 = p1 + p2;
        uint64_t v2 = p2;
        uint64_t v3 = 0ULL;
        uint64_t v4 = 0ULL - p1;
        const uint8_t *limit = end - 32;
        do {
            v1 = xxh_round(v1, xxh_read64(p));
            v2 = xxh_round(v2, xxh_read64(p + 8));
            v3 = xxh_round(v3, xxh_read64(p + 16));
            v4 = xxh_round(v4, xxh_read64(p + 24));
            p += 32;
        } while (p <= limit);
        h64 = xxh_rotl64(v1, 1) + xxh_rotl64(v2, 7) +
              xxh_rotl64(v3, 12) + xxh_rotl64(v4, 18);
        h64 = xxh_merge(h64, v1);
        h64 = xxh_merge(h64, v2);
        h64 = xxh_merge(h64, v3);
        h64 = xxh_merge(h64, v4);
    } else {
        h64 = p5;
    }
    h64 += (uint64_t)len;
    while ((size_t)(end - p) >= 8u) {
        uint64_t k1 = xxh_round(0ULL, xxh_read64(p));
        h64 ^= k1;
        h64 = xxh_rotl64(h64, 27) * p1 + p4;
        p += 8;
    }
    if ((size_t)(end - p) >= 4u) {
        h64 ^= (uint64_t)xxh_read32(p) * p1;
        h64 = xxh_rotl64(h64, 23) * p2 + p3;
        p += 4;
    }
    while (p < end) {
        h64 ^= (uint64_t)(*p) * p5;
        h64 = xxh_rotl64(h64, 11) * p1;
        p++;
    }
    h64 ^= h64 >> 33;
    h64 *= p2;
    h64 ^= h64 >> 29;
    h64 *= p3;
    h64 ^= h64 >> 32;
    free(buf);
    printf("%016llx\n", (unsigned long long)h64);
    return 0;
}
