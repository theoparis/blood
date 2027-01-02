#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LZ_HBITS 14u
#define LZ_HSIZE (1u << LZ_HBITS)
#define LZ_CHAIN 8

static uint64_t splitmix64(uint64_t *state) {
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static uint32_t load32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t lz_hash(const uint8_t *p) {
    return (load32(p) * 2654435761u) >> (32u - LZ_HBITS);
}

static size_t lz_compress(const uint8_t *in, size_t n, uint8_t *out, int32_t *head, int32_t *prev) {
    for (uint32_t i = 0; i < LZ_HSIZE; i++) {
        head[i] = -1;
    }
    size_t pos = 0;
    size_t anchor = 0;
    size_t op = 0;
    while (pos + 4u <= n) {
        uint32_t h = lz_hash(in + pos);
        int32_t cand = head[h];
        prev[pos] = cand;
        head[h] = (int32_t)pos;
        int32_t best_ref = -1;
        size_t best_len = 0;
        int probes = 0;
        while (cand >= 0 && probes < LZ_CHAIN) {
            if (pos - (size_t)cand > 32768u) {
                break;
            }
            if (load32(in + (size_t)cand) == load32(in + pos)) {
                size_t mlen = 4;
                while (pos + mlen < n && in[(size_t)cand + mlen] == in[pos + mlen]) {
                    mlen++;
                }
                if (mlen > best_len) {
                    best_len = mlen;
                    best_ref = cand;
                    if (mlen >= 128u) {
                        break;
                    }
                }
            }
            cand = prev[(size_t)cand];
            probes++;
        }
        if (best_ref >= 0) {
            size_t lit = pos - anchor;
            size_t ml = best_len;
            size_t lit_nib = lit < 15u ? lit : 15u;
            size_t ml_nib = (ml - 4u) < 15u ? (ml - 4u) : 15u;
            out[op++] = (uint8_t)((lit_nib << 4) | ml_nib);
            if (lit >= 15u) {
                size_t rem = lit - 15u;
                while (rem >= 255u) {
                    out[op++] = 255u;
                    rem -= 255u;
                }
                out[op++] = (uint8_t)rem;
            }
            memcpy(out + op, in + anchor, lit);
            op += lit;
            size_t off = pos - (size_t)best_ref;
            out[op++] = (uint8_t)(off & 0xFFu);
            out[op++] = (uint8_t)((off >> 8) & 0xFFu);
            if (ml - 4u >= 15u) {
                size_t rem = ml - 4u - 15u;
                while (rem >= 255u) {
                    out[op++] = 255u;
                    rem -= 255u;
                }
                out[op++] = (uint8_t)rem;
            }
            size_t end = pos + ml;
            for (size_t q = pos + 1u; q < end && q + 4u <= n; q++) {
                uint32_t h2 = lz_hash(in + q);
                prev[q] = head[h2];
                head[h2] = (int32_t)q;
            }
            pos = end;
            anchor = pos;
        } else {
            pos++;
        }
    }
    size_t lit = n - anchor;
    size_t lit_nib = lit < 15u ? lit : 15u;
    out[op++] = (uint8_t)(lit_nib << 4);
    if (lit >= 15u) {
        size_t rem = lit - 15u;
        while (rem >= 255u) {
            out[op++] = 255u;
            rem -= 255u;
        }
        out[op++] = (uint8_t)rem;
    }
    memcpy(out + op, in + anchor, lit);
    op += lit;
    return op;
}

static int lz_decompress(const uint8_t *in, size_t clen, uint8_t *out, size_t out_cap, size_t *out_len) {
    size_t ip = 0;
    size_t op = 0;
    while (ip < clen) {
        uint8_t token = in[ip++];
        size_t lit = (size_t)(token >> 4);
        if (lit == 15u) {
            for (;;) {
                if (ip >= clen) {
                    return 0;
                }
                uint8_t b = in[ip++];
                lit += b;
                if (b != 255u) {
                    break;
                }
            }
        }
        if (op + lit > out_cap || ip + lit > clen) {
            return 0;
        }
        memcpy(out + op, in + ip, lit);
        ip += lit;
        op += lit;
        if (ip >= clen) {
            break;
        }
        size_t ml = (size_t)(token & 0x0Fu);
        if (ml == 15u) {
            for (;;) {
                if (ip >= clen) {
                    return 0;
                }
                uint8_t b = in[ip++];
                ml += b;
                if (b != 255u) {
                    break;
                }
            }
        }
        ml += 4u;
        if (ip + 2u > clen) {
            return 0;
        }
        size_t off = (size_t)in[ip] | ((size_t)in[ip + 1u] << 8);
        ip += 2u;
        if (off == 0 || off > op || op + ml > out_cap) {
            return 0;
        }
        for (size_t i = 0; i < ml; i++) {
            out[op + i] = out[op + i - off];
        }
        op += ml;
    }
    *out_len = op;
    return 1;
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    size_t n = small ? 8192u : 65536u;
    uint64_t reps = small ? 4u : 96u;
    uint8_t *in = (uint8_t *)malloc(n);
    uint8_t *comp = (uint8_t *)malloc(n * 2u + 512u);
    uint8_t *dec = (uint8_t *)malloc(n + 64u);
    int32_t *head = (int32_t *)malloc((size_t)LZ_HSIZE * sizeof(int32_t));
    int32_t *prev = (int32_t *)malloc(n * sizeof(int32_t));
    if (!in || !comp || !dec || !head || !prev) {
        free(in); free(comp); free(dec); free(head); free(prev);
        return 1;
    }
    const char *alpha = "abcdefghij0123456789";
    uint64_t seed = 0x6A09E667F3BCC908ULL;
    for (size_t i = 0; i < n; i++) {
        uint64_t r = splitmix64(&seed);
        if (i >= 32u && (r & 3u) == 0u) {
            size_t max_off = i < 128u ? i : 128u;
            size_t off = 1u + (size_t)((r >> 8) % max_off);
            in[i] = in[i - off];
        } else {
            in[i] = (uint8_t)alpha[(r >> 16) % 20u];
        }
    }
    uint64_t hash = 14695981039346656037ULL;
    for (uint64_t rep = 0; rep < reps; rep++) {
        size_t clen = lz_compress(in, n, comp, head, prev);
        size_t dlen = 0;
        int ok = lz_decompress(comp, clen, dec, n + 64u, &dlen);
        if (!ok || dlen != n || memcmp(dec, in, n) != 0) {
            hash ^= 0xBADBADBADULL;
        }
        hash ^= (uint64_t)clen;
        hash *= 1099511628211ULL;
        for (size_t i = 0; i < clen; i += 7u) {
            hash ^= comp[i];
            hash *= 1099511628211ULL;
        }
        hash ^= dec[(size_t)rep % n];
        hash *= 1099511628211ULL;
        in[(size_t)rep % n] ^= (uint8_t)(rep + 1u);
    }
    free(in); free(comp); free(dec); free(head); free(prev);
    printf("%016llx\n", (unsigned long long)hash);
    return 0;
}
