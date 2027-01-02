#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t sbox[256];
static uint32_t te0[256];
static uint32_t te1[256];
static uint32_t te2[256];
static uint32_t te3[256];

static uint8_t gf_mul(uint8_t a, uint8_t b) {
    uint8_t p = 0;
    for (int i = 0; i < 8; i++) {
        if (b & 1u) {
            p ^= a;
        }
        uint8_t hi = (uint8_t)(a & 0x80u);
        a = (uint8_t)(a << 1);
        if (hi) {
            a ^= 0x1bu;
        }
        b >>= 1;
    }
    return p;
}

static uint8_t rotl8(uint8_t x, unsigned n) {
    return (uint8_t)((x << n) | (x >> (8u - n)));
}

static void aes_init_tables(void) {
    for (unsigned i = 0; i < 256u; i++) {
        uint8_t base = (uint8_t)i;
        uint8_t inv = 0;
        if (i != 0u) {
            uint8_t p = 1;
            uint8_t e = 254;
            uint8_t b = base;
            while (e != 0u) {
                if (e & 1u) {
                    p = gf_mul(p, b);
                }
                b = gf_mul(b, b);
                e >>= 1;
            }
            inv = p;
        }
        uint8_t s = (uint8_t)(inv ^ rotl8(inv, 1) ^ rotl8(inv, 2) ^
                              rotl8(inv, 3) ^ rotl8(inv, 4) ^ 0x63u);
        sbox[i] = s;
    }
    for (unsigned i = 0; i < 256u; i++) {
        uint8_t s = sbox[i];
        uint8_t s2 = gf_mul(s, 2);
        uint8_t s3 = (uint8_t)(s2 ^ s);
        te0[i] = ((uint32_t)s2 << 24) | ((uint32_t)s << 16) |
                 ((uint32_t)s << 8) | (uint32_t)s3;
        te1[i] = (te0[i] >> 8) | (te0[i] << 24);
        te2[i] = (te1[i] >> 8) | (te1[i] << 24);
        te3[i] = (te2[i] >> 8) | (te2[i] << 24);
    }
}

static void aes_expand_key(const uint8_t key[16], uint32_t rk[44]) {
    for (int i = 0; i < 4; i++) {
        rk[i] = ((uint32_t)key[4 * i] << 24) | ((uint32_t)key[4 * i + 1] << 16) |
                ((uint32_t)key[4 * i + 2] << 8) | (uint32_t)key[4 * i + 3];
    }
    uint8_t rcon = 1;
    for (int i = 4; i < 44; i++) {
        uint32_t t = rk[i - 1];
        if (i % 4 == 0) {
            t = (t << 8) | (t >> 24);
            t = ((uint32_t)sbox[(t >> 24) & 0xFFu] << 24) |
                ((uint32_t)sbox[(t >> 16) & 0xFFu] << 16) |
                ((uint32_t)sbox[(t >> 8) & 0xFFu] << 8) |
                (uint32_t)sbox[t & 0xFFu];
            t ^= (uint32_t)rcon << 24;
            rcon = gf_mul(rcon, 2);
        }
        rk[i] = rk[i - 4] ^ t;
    }
}

static void aes_encrypt_block(const uint32_t rk[44], const uint8_t in[16], uint8_t out[16]) {
    uint32_t s0 = (((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) |
                   ((uint32_t)in[2] << 8) | (uint32_t)in[3]) ^ rk[0];
    uint32_t s1 = (((uint32_t)in[4] << 24) | ((uint32_t)in[5] << 16) |
                   ((uint32_t)in[6] << 8) | (uint32_t)in[7]) ^ rk[1];
    uint32_t s2 = (((uint32_t)in[8] << 24) | ((uint32_t)in[9] << 16) |
                   ((uint32_t)in[10] << 8) | (uint32_t)in[11]) ^ rk[2];
    uint32_t s3 = (((uint32_t)in[12] << 24) | ((uint32_t)in[13] << 16) |
                   ((uint32_t)in[14] << 8) | (uint32_t)in[15]) ^ rk[3];
    for (int r = 1; r <= 9; r++) {
        uint32_t t0 = te0[(s0 >> 24) & 0xFFu] ^ te1[(s1 >> 16) & 0xFFu] ^
                      te2[(s2 >> 8) & 0xFFu] ^ te3[s3 & 0xFFu] ^ rk[4 * r];
        uint32_t t1 = te0[(s1 >> 24) & 0xFFu] ^ te1[(s2 >> 16) & 0xFFu] ^
                      te2[(s3 >> 8) & 0xFFu] ^ te3[s0 & 0xFFu] ^ rk[4 * r + 1];
        uint32_t t2 = te0[(s2 >> 24) & 0xFFu] ^ te1[(s3 >> 16) & 0xFFu] ^
                      te2[(s0 >> 8) & 0xFFu] ^ te3[s1 & 0xFFu] ^ rk[4 * r + 2];
        uint32_t t3 = te0[(s3 >> 24) & 0xFFu] ^ te1[(s0 >> 16) & 0xFFu] ^
                      te2[(s1 >> 8) & 0xFFu] ^ te3[s2 & 0xFFu] ^ rk[4 * r + 3];
        s0 = t0; s1 = t1; s2 = t2; s3 = t3;
    }
    uint32_t o0 = (((uint32_t)sbox[(s0 >> 24) & 0xFFu] << 24) |
                   ((uint32_t)sbox[(s1 >> 16) & 0xFFu] << 16) |
                   ((uint32_t)sbox[(s2 >> 8) & 0xFFu] << 8) |
                   (uint32_t)sbox[s3 & 0xFFu]) ^ rk[40];
    uint32_t o1 = (((uint32_t)sbox[(s1 >> 24) & 0xFFu] << 24) |
                   ((uint32_t)sbox[(s2 >> 16) & 0xFFu] << 16) |
                   ((uint32_t)sbox[(s3 >> 8) & 0xFFu] << 8) |
                   (uint32_t)sbox[s0 & 0xFFu]) ^ rk[41];
    uint32_t o2 = (((uint32_t)sbox[(s2 >> 24) & 0xFFu] << 24) |
                   ((uint32_t)sbox[(s3 >> 16) & 0xFFu] << 16) |
                   ((uint32_t)sbox[(s0 >> 8) & 0xFFu] << 8) |
                   (uint32_t)sbox[s1 & 0xFFu]) ^ rk[42];
    uint32_t o3 = (((uint32_t)sbox[(s3 >> 24) & 0xFFu] << 24) |
                   ((uint32_t)sbox[(s0 >> 16) & 0xFFu] << 16) |
                   ((uint32_t)sbox[(s1 >> 8) & 0xFFu] << 8) |
                   (uint32_t)sbox[s2 & 0xFFu]) ^ rk[43];
    out[0] = (uint8_t)(o0 >> 24); out[1] = (uint8_t)(o0 >> 16);
    out[2] = (uint8_t)(o0 >> 8); out[3] = (uint8_t)o0;
    out[4] = (uint8_t)(o1 >> 24); out[5] = (uint8_t)(o1 >> 16);
    out[6] = (uint8_t)(o1 >> 8); out[7] = (uint8_t)o1;
    out[8] = (uint8_t)(o2 >> 24); out[9] = (uint8_t)(o2 >> 16);
    out[10] = (uint8_t)(o2 >> 8); out[11] = (uint8_t)o2;
    out[12] = (uint8_t)(o3 >> 24); out[13] = (uint8_t)(o3 >> 16);
    out[14] = (uint8_t)(o3 >> 8); out[15] = (uint8_t)o3;
}

static void aes_ctr(const uint32_t rk[44], uint8_t *buf, size_t len, uint64_t start_ctr) {
    uint8_t ctr[16];
    uint8_t ks[16];
    uint64_t c = start_ctr;
    for (size_t i = 0; i < 8; i++) {
        ctr[i] = 0;
        ctr[i + 8] = (uint8_t)(c >> (56u - 8u * (unsigned)i));
    }
    size_t pos = 0;
    while (pos < len) {
        aes_encrypt_block(rk, ctr, ks);
        for (int i = 15; i >= 8; i--) {
            if (++ctr[i] != 0) {
                break;
            }
        }
        size_t chunk = len - pos;
        if (chunk > 16u) {
            chunk = 16u;
        }
        for (size_t i = 0; i < chunk; i++) {
            buf[pos + i] ^= ks[i];
        }
        pos += chunk;
    }
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    size_t len = small ? (16u * 1024u) : (256u * 1024u);
    uint64_t rounds = small ? 2u : 96u;
    aes_init_tables();
    uint8_t key[16];
    uint64_t seed = 0x0123456789ABCDEFULL;
    for (int i = 0; i < 16; i++) {
        uint64_t z = (seed += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        key[i] = (uint8_t)(z ^ (z >> 31));
    }
    uint32_t rk[44];
    aes_expand_key(key, rk);
    uint8_t *buf = (uint8_t *)malloc(len);
    if (!buf) {
        return 1;
    }
    uint64_t s2 = 0xFEDCBA9876543210ULL;
    for (size_t i = 0; i < len; i++) {
        uint64_t z = (s2 += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        buf[i] = (uint8_t)(z ^ (z >> 31));
    }
    uint64_t ctr = 0x1122334455667788ULL;
    uint64_t hash = 14695981039346656037ULL;
    for (uint64_t r = 0; r < rounds; r++) {
        aes_ctr(rk, buf, len, ctr + r * 65536u);
        for (size_t i = 0; i < len; i += 64u) {
            hash ^= buf[i];
            hash *= 1099511628211ULL;
        }
    }
    free(buf);
    printf("%016llx\n", (unsigned long long)hash);
    return 0;
}
