#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BWT_N 4096u

static uint64_t splitmix64(uint64_t *state) {
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static uint32_t bwt_forward(const uint8_t *s, uint8_t *last, uint32_t *p, uint32_t *c, uint32_t *pn, uint32_t *cn) {
    const uint32_t n = BWT_N;
    uint32_t cnt[256];
    uint32_t cntc[BWT_N];
    for (uint32_t i = 0; i < 256u; i++) {
        cnt[i] = 0;
    }
    for (uint32_t i = 0; i < n; i++) {
        cnt[s[i]]++;
    }
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 256u; i++) {
        uint32_t v = cnt[i];
        cnt[i] = sum;
        sum += v;
    }
    for (uint32_t i = 0; i < n; i++) {
        p[cnt[s[i]]++] = i;
    }
    uint32_t classes = 1;
    c[p[0]] = 0;
    for (uint32_t i = 1; i < n; i++) {
        if (s[p[i]] != s[p[i - 1u]]) {
            classes++;
        }
        c[p[i]] = classes - 1u;
    }
    for (uint32_t shift = 1; shift < n; shift <<= 1) {
        for (uint32_t i = 0; i < n; i++) {
            uint32_t v = p[i] >= shift ? p[i] - shift : p[i] + n - shift;
            pn[i] = v;
        }
        for (uint32_t i = 0; i < classes; i++) {
            cntc[i] = 0;
        }
        for (uint32_t i = 0; i < n; i++) {
            cntc[c[pn[i]]]++;
        }
        sum = 0;
        for (uint32_t i = 0; i < classes; i++) {
            uint32_t v = cntc[i];
            cntc[i] = sum;
            sum += v;
        }
        for (uint32_t i = 0; i < n; i++) {
            uint32_t v = pn[i];
            p[cntc[c[v]]++] = v;
        }
        cn[p[0]] = 0;
        uint32_t new_classes = 1;
        for (uint32_t i = 1; i < n; i++) {
            uint32_t cur = p[i];
            uint32_t prev = p[i - 1u];
            uint32_t cur2 = cur + shift < n ? cur + shift : cur + shift - n;
            uint32_t prev2 = prev + shift < n ? prev + shift : prev + shift - n;
            if (c[cur] != c[prev] || c[cur2] != c[prev2]) {
                new_classes++;
            }
            cn[cur] = new_classes - 1u;
        }
        for (uint32_t i = 0; i < n; i++) {
            c[i] = cn[i];
        }
        classes = new_classes;
        if (classes == n) {
            break;
        }
    }
    uint32_t primary = 0;
    for (uint32_t i = 0; i < n; i++) {
        last[i] = s[p[i] > 0 ? p[i] - 1u : n - 1u];
        if (p[i] == 0) {
            primary = i;
        }
    }
    return primary;
}

static void bwt_inverse(const uint8_t *last, uint32_t primary, uint8_t *out, uint32_t *lf) {
    const uint32_t n = BWT_N;
    uint32_t cnt[256];
    for (uint32_t i = 0; i < 256u; i++) {
        cnt[i] = 0;
    }
    for (uint32_t i = 0; i < n; i++) {
        cnt[last[i]]++;
    }
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 256u; i++) {
        uint32_t v = cnt[i];
        cnt[i] = sum;
        sum += v;
    }
    for (uint32_t i = 0; i < n; i++) {
        lf[i] = cnt[last[i]]++;
    }
    uint32_t row = primary;
    for (uint32_t k = n; k > 0; k--) {
        out[k - 1u] = last[row];
        row = lf[row];
    }
}

static size_t mtf_encode(const uint8_t *in, uint8_t *out) {
    uint8_t tbl[256];
    for (uint32_t i = 0; i < 256u; i++) {
        tbl[i] = (uint8_t)i;
    }
    for (uint32_t i = 0; i < BWT_N; i++) {
        uint8_t b = in[i];
        uint32_t pos = 0;
        while (tbl[pos] != b) {
            pos++;
        }
        out[i] = (uint8_t)pos;
        for (uint32_t j = pos; j > 0; j--) {
            tbl[j] = tbl[j - 1u];
        }
        tbl[0] = b;
    }
    return BWT_N;
}

static void mtf_decode(const uint8_t *in, uint8_t *out) {
    uint8_t tbl[256];
    for (uint32_t i = 0; i < 256u; i++) {
        tbl[i] = (uint8_t)i;
    }
    for (uint32_t i = 0; i < BWT_N; i++) {
        uint32_t pos = in[i];
        uint8_t b = tbl[pos];
        out[i] = b;
        for (uint32_t j = pos; j > 0; j--) {
            tbl[j] = tbl[j - 1u];
        }
        tbl[0] = b;
    }
}

static size_t rle_encode(const uint8_t *in, uint8_t *out) {
    size_t op = 0;
    uint32_t i = 0;
    while (i < BWT_N) {
        if (in[i] == 0) {
            uint32_t run = 0;
            while (i < BWT_N && in[i] == 0) {
                run++;
                i++;
            }
            out[op++] = 0;
            uint32_t rem = run;
            while (rem >= 255u) {
                out[op++] = 255u;
                rem -= 255u;
            }
            out[op++] = (uint8_t)rem;
        } else {
            out[op++] = in[i];
            i++;
        }
    }
    return op;
}

static size_t rle_decode(const uint8_t *in, size_t clen, uint8_t *out) {
    size_t ip = 0;
    uint32_t op = 0;
    while (ip < clen) {
        uint8_t b = in[ip++];
        if (b == 0) {
            uint32_t run = 0;
            for (;;) {
                if (ip >= clen) {
                    return 0;
                }
                uint8_t v = in[ip++];
                run += v;
                if (v != 255u) {
                    break;
                }
            }
            if (op + run > BWT_N) {
                return 0;
            }
            for (uint32_t k = 0; k < run; k++) {
                out[op++] = 0;
            }
        } else {
            if (op >= BWT_N) {
                return 0;
            }
            out[op++] = b;
        }
    }
    return op;
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    uint64_t blocks = small ? 12u : 440u;
    uint8_t *s = (uint8_t *)malloc(BWT_N);
    uint8_t *last = (uint8_t *)malloc(BWT_N);
    uint8_t *mtf = (uint8_t *)malloc(BWT_N);
    uint8_t *rle = (uint8_t *)malloc(BWT_N * 2u + 16u);
    uint8_t *dec_rle = (uint8_t *)malloc(BWT_N);
    uint8_t *dec_mtf = (uint8_t *)malloc(BWT_N);
    uint8_t *rec = (uint8_t *)malloc(BWT_N);
    uint32_t *p = (uint32_t *)malloc(BWT_N * sizeof(uint32_t));
    uint32_t *c = (uint32_t *)malloc(BWT_N * sizeof(uint32_t));
    uint32_t *pn = (uint32_t *)malloc(BWT_N * sizeof(uint32_t));
    uint32_t *cn = (uint32_t *)malloc(BWT_N * sizeof(uint32_t));
    uint32_t *lf = (uint32_t *)malloc(BWT_N * sizeof(uint32_t));
    if (!s || !last || !mtf || !rle || !dec_rle || !dec_mtf || !rec ||
        !p || !c || !pn || !cn || !lf) {
        free(s); free(last); free(mtf); free(rle); free(dec_rle); free(dec_mtf);
        free(rec); free(p); free(c); free(pn); free(cn); free(lf);
        return 1;
    }
    const char *alpha = "aaaabbbbccccddddeeffggggghhhiijjkkllmmnnoooppp";
    size_t alen = strlen(alpha);
    uint64_t seed = 0x1111222233334444ULL;
    uint64_t hash = 14695981039346656037ULL;
    for (uint64_t b = 0; b < blocks; b++) {
        for (uint32_t i = 0; i < BWT_N; i++) {
            uint64_t r = splitmix64(&seed);
            if ((r & 7u) == 0u && i > 0) {
                s[i] = s[i - 1u];
            } else {
                s[i] = (uint8_t)alpha[(r >> 20) % alen];
            }
        }
        uint32_t primary = bwt_forward(s, last, p, c, pn, cn);
        mtf_encode(last, mtf);
        size_t rlen = rle_encode(mtf, rle);
        uint32_t dlen = 0;
        size_t drlen = rle_decode(rle, rlen, dec_rle);
        if (drlen == BWT_N) {
            dlen = BWT_N;
        }
        mtf_decode(dec_rle, dec_mtf);
        bwt_inverse(dec_mtf, primary, rec, lf);
        if (dlen != BWT_N || memcmp(rec, s, BWT_N) != 0) {
            hash ^= 0xDEADBEEFULL;
        }
        hash ^= (uint64_t)rlen;
        hash *= 1099511628211ULL;
        hash ^= (uint64_t)primary;
        hash *= 1099511628211ULL;
        for (uint32_t i = 0; i < BWT_N; i += 17u) {
            hash ^= last[i];
            hash *= 1099511628211ULL;
        }
        for (size_t i = 0; i < rlen; i += 13u) {
            hash ^= rle[i];
            hash *= 1099511628211ULL;
        }
    }
    free(s); free(last); free(mtf); free(rle); free(dec_rle); free(dec_mtf);
    free(rec); free(p); free(c); free(pn); free(cn); free(lf);
    printf("%016llx\n", (unsigned long long)hash);
    return 0;
}
