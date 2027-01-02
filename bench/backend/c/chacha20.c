#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t rotl32(uint32_t v, unsigned n) {
    return (v << n) | (v >> (32u - n));
}

static uint32_t load32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

#define QR(a, b, c, d)        \
    do {                      \
        a += b;               \
        d ^= a;               \
        d = rotl32(d, 16);    \
        c += d;               \
        b ^= c;               \
        b = rotl32(b, 12);    \
        a += b;               \
        d ^= a;               \
        d = rotl32(d, 8);     \
        c += d;               \
        b ^= c;               \
        b = rotl32(b, 7);     \
    } while (0)

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    uint64_t total = small ? (64u * 1024u) : (8u * 1024u * 1024u);
    uint8_t key[32];
    uint8_t nonce[12];
    for (int i = 0; i < 32; i++) {
        key[i] = (uint8_t)(i * 7 + 3);
    }
    for (int i = 0; i < 12; i++) {
        nonce[i] = (uint8_t)(i * 11 + 5);
    }
    uint32_t base[16];
    base[0] = 0x61707865u;
    base[1] = 0x3320646eu;
    base[2] = 0x79622d32u;
    base[3] = 0x6b206574u;
    for (int i = 0; i < 8; i++) {
        base[4 + i] = load32le(key + i * 4);
    }
    base[12] = 0u;
    for (int i = 0; i < 3; i++) {
        base[13 + i] = load32le(nonce + i * 4);
    }

    uint64_t hash = 14695981039346656037ULL;
    uint64_t remaining = total;
    uint32_t counter = 0u;
    while (remaining > 0) {
        base[12] = counter;
        uint32_t x[16];
        for (int i = 0; i < 16; i++) {
            x[i] = base[i];
        }
        for (int r = 0; r < 10; r++) {
            QR(x[0], x[4], x[8], x[12]);
            QR(x[1], x[5], x[9], x[13]);
            QR(x[2], x[6], x[10], x[14]);
            QR(x[3], x[7], x[11], x[15]);
            QR(x[0], x[5], x[10], x[15]);
            QR(x[1], x[6], x[11], x[12]);
            QR(x[2], x[7], x[8], x[13]);
            QR(x[3], x[4], x[9], x[14]);
        }
        uint8_t ks[64];
        for (int i = 0; i < 16; i++) {
            uint32_t v = x[i] + base[i];
            ks[i * 4 + 0] = (uint8_t)v;
            ks[i * 4 + 1] = (uint8_t)(v >> 8);
            ks[i * 4 + 2] = (uint8_t)(v >> 16);
            ks[i * 4 + 3] = (uint8_t)(v >> 24);
        }
        uint64_t take = remaining < 64u ? remaining : 64u;
        for (uint64_t i = 0; i < take; i++) {
            hash ^= (uint64_t)ks[i];
            hash *= 1099511628211ULL;
        }
        remaining -= take;
        counter++;
    }
    printf("%016llx\n", (unsigned long long)hash);
    return 0;
}
