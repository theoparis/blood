#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char b64_alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static size_t b64_encode(const uint8_t *in, size_t n, char *out) {
    size_t i = 0;
    size_t o = 0;
    while (i + 3u <= n) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | (uint32_t)in[i + 2];
        out[o++] = b64_alphabet[(v >> 18) & 63u];
        out[o++] = b64_alphabet[(v >> 12) & 63u];
        out[o++] = b64_alphabet[(v >> 6) & 63u];
        out[o++] = b64_alphabet[v & 63u];
        i += 3u;
    }
    if (n - i == 1u) {
        uint32_t v = (uint32_t)in[i] << 16;
        out[o++] = b64_alphabet[(v >> 18) & 63u];
        out[o++] = b64_alphabet[(v >> 12) & 63u];
        out[o++] = '=';
        out[o++] = '=';
    } else if (n - i == 2u) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8);
        out[o++] = b64_alphabet[(v >> 18) & 63u];
        out[o++] = b64_alphabet[(v >> 12) & 63u];
        out[o++] = b64_alphabet[(v >> 6) & 63u];
        out[o++] = '=';
    }
    out[o] = '\0';
    return o;
}

static int b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') {
        return (int)(c - 'A');
    }
    if (c >= 'a' && c <= 'z') {
        return (int)(c - 'a') + 26;
    }
    if (c >= '0' && c <= '9') {
        return (int)(c - '0') + 52;
    }
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

static size_t b64_decode(const char *in, size_t n, uint8_t *out) {
    size_t i = 0;
    size_t o = 0;
    while (i + 4u <= n) {
        int a = b64_val((unsigned char)in[i]);
        int b = b64_val((unsigned char)in[i + 1]);
        if (a < 0 || b < 0) {
            break;
        }
        uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12);
        if (in[i + 2] == '=') {
            out[o++] = (uint8_t)(v >> 16);
            break;
        }
        int c = b64_val((unsigned char)in[i + 2]);
        if (c < 0) {
            break;
        }
        v |= (uint32_t)c << 6;
        if (in[i + 3] == '=') {
            out[o++] = (uint8_t)(v >> 16);
            out[o++] = (uint8_t)(v >> 8);
            break;
        }
        int d = b64_val((unsigned char)in[i + 3]);
        if (d < 0) {
            break;
        }
        v |= (uint32_t)d;
        out[o++] = (uint8_t)(v >> 16);
        out[o++] = (uint8_t)(v >> 8);
        out[o++] = (uint8_t)v;
        i += 4u;
    }
    return o;
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    size_t n = small ? (32u * 1024u) : (4u * 1024u * 1024u);
    uint8_t *in = (uint8_t *)malloc(n);
    uint8_t *dec = (uint8_t *)malloc(n);
    size_t enc_cap = 4u * ((n + 2u) / 3u) + 1u;
    char *enc = (char *)malloc(enc_cap);
    if (!in || !dec || !enc) {
        free(in);
        free(dec);
        free(enc);
        return 1;
    }
    uint32_t x = 0xC0FFEE11u;
    for (size_t i = 0; i < n; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        in[i] = (uint8_t)x;
    }
    size_t enc_len = b64_encode(in, n, enc);
    size_t dec_len = b64_decode(enc, enc_len, dec);
    uint64_t hash = 14695981039346656037ULL;
    for (size_t i = 0; i < enc_len; i++) {
        hash ^= (uint64_t)(uint8_t)enc[i];
        hash *= 1099511628211ULL;
    }
    int match = (dec_len == n && memcmp(in, dec, n) == 0) ? 1 : 0;
    printf("%016llx %llu %d\n", (unsigned long long)hash,
           (unsigned long long)enc_len, match);
    free(in);
    free(dec);
    free(enc);
    return 0;
}
