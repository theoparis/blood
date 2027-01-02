#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t blake_iv[8] = {
    0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
    0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u
};

static const uint8_t blake_sigma[10][16] = {
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
    {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
    {11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4},
    {7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8},
    {9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13},
    {2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9},
    {12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11},
    {13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10},
    {6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5},
    {10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0}
};

static uint32_t rotr32(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

static uint32_t load32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void store32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void g_mix(uint32_t *v, unsigned a, unsigned b, unsigned c, unsigned d,
                  uint32_t x, uint32_t y) {
    v[a] = v[a] + v[b] + x;
    v[d] = rotr32(v[d] ^ v[a], 16);
    v[c] = v[c] + v[d];
    v[b] = rotr32(v[b] ^ v[c], 12);
    v[a] = v[a] + v[b] + y;
    v[d] = rotr32(v[d] ^ v[a], 8);
    v[c] = v[c] + v[d];
    v[b] = rotr32(v[b] ^ v[c], 7);
}

static void blake2s_compress(uint32_t h[8], const uint8_t block[64],
                             uint64_t t, int last) {
    uint32_t m[16];
    for (int i = 0; i < 16; i++) {
        m[i] = load32_le(block + (size_t)i * 4u);
    }
    uint32_t v[16];
    for (int i = 0; i < 8; i++) {
        v[i] = h[i];
        v[i + 8] = blake_iv[i];
    }
    v[12] ^= (uint32_t)t;
    v[13] ^= (uint32_t)(t >> 32);
    if (last) {
        v[14] ^= 0xFFFFFFFFu;
    }
    for (int r = 0; r < 10; r++) {
        const uint8_t *s = blake_sigma[r];
        g_mix(v, 0, 4, 8, 12, m[s[0]], m[s[1]]);
        g_mix(v, 1, 5, 9, 13, m[s[2]], m[s[3]]);
        g_mix(v, 2, 6, 10, 14, m[s[4]], m[s[5]]);
        g_mix(v, 3, 7, 11, 15, m[s[6]], m[s[7]]);
        g_mix(v, 0, 5, 10, 15, m[s[8]], m[s[9]]);
        g_mix(v, 1, 6, 11, 12, m[s[10]], m[s[11]]);
        g_mix(v, 2, 7, 8, 13, m[s[12]], m[s[13]]);
        g_mix(v, 3, 4, 9, 14, m[s[14]], m[s[15]]);
    }
    for (int i = 0; i < 8; i++) {
        h[i] ^= v[i] ^ v[i + 8];
    }
}

static void blake2s_256(const uint8_t *data, size_t len, uint8_t out[32]) {
    uint32_t h[8];
    memcpy(h, blake_iv, sizeof(h));
    h[0] ^= 0x01010020u;
    size_t full = len / 64u;
    uint64_t t = 0;
    for (size_t i = 0; i + 1u < full; i++) {
        t += 64u;
        blake2s_compress(h, data + i * 64u, t, 0);
    }
    uint8_t last_block[64];
    memset(last_block, 0, sizeof(last_block));
    size_t rem_start = full * 64u;
    size_t rem = len - rem_start;
    if (rem > 0) {
        memcpy(last_block, data + rem_start, rem);
    }
    t += rem;
    blake2s_compress(h, last_block, t, 1);
    for (int i = 0; i < 8; i++) {
        store32_le(out + (size_t)i * 4u, h[i]);
    }
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    const size_t len = 64u * 1024u;
    uint64_t rounds = small ? 2u : 512u;
    uint8_t *buf = (uint8_t *)malloc(len);
    if (!buf) {
        return 1;
    }
    uint64_t seed = 0x243F6A8885A308D3ULL;
    for (size_t i = 0; i < len; i++) {
        uint64_t z = (seed += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        buf[i] = (uint8_t)(z ^ (z >> 31));
    }
    uint64_t hash = 14695981039346656037ULL;
    uint8_t digest[32];
    for (uint64_t r = 0; r < rounds; r++) {
        buf[0] = (uint8_t)(buf[0] ^ (uint8_t)r ^ 0x5Au);
        blake2s_256(buf, len, digest);
        for (int i = 0; i < 32; i++) {
            hash ^= digest[i];
            hash *= 1099511628211ULL;
        }
    }
    free(buf);
    printf("%016llx\n", (unsigned long long)hash);
    return 0;
}
