#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    size_t len = small ? (64u * 1024u) : (16u * 1024u * 1024u);
    uint8_t *buf = (uint8_t *)malloc(len);
    if (!buf) {
        return 1;
    }
    uint32_t x = 0x13579BDFu;
    size_t pos = 0;
    while (pos < len) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        uint32_t r = x;
        uint32_t sel = r % 10u;
        if (sel < 5u) {
            buf[pos++] = (uint8_t)(0x20u + ((r >> 8) % 95u));
        } else if (sel < 8u) {
            if (len - pos < 2u) {
                break;
            }
            uint32_t cp = 0x80u + (r % (0x800u - 0x80u));
            buf[pos++] = (uint8_t)(0xC0u | (cp >> 6));
            buf[pos++] = (uint8_t)(0x80u | (cp & 0x3Fu));
        } else if (sel < 9u) {
            if (len - pos < 3u) {
                break;
            }
            uint32_t cp = 0x800u + (r % (0xD800u - 0x800u));
            buf[pos++] = (uint8_t)(0xE0u | (cp >> 12));
            buf[pos++] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
            buf[pos++] = (uint8_t)(0x80u | (cp & 0x3Fu));
        } else {
            if (len - pos < 4u) {
                break;
            }
            uint32_t cp = 0x10000u + (r % (0x110000u - 0x10000u));
            buf[pos++] = (uint8_t)(0xF0u | (cp >> 18));
            buf[pos++] = (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu));
            buf[pos++] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
            buf[pos++] = (uint8_t)(0x80u | (cp & 0x3Fu));
        }
    }
    while (pos < len) {
        buf[pos++] = (uint8_t)'a';
    }
    uint64_t cps = 0;
    uint64_t ascii = 0;
    uint64_t multi = 0;
    uint64_t hash = 14695981039346656037ULL;
    size_t i = 0;
    while (i < len) {
        uint8_t b = buf[i];
        size_t adv = 1;
        if (b < 0x80u) {
            ascii++;
        } else if ((b & 0xE0u) == 0xC0u) {
            adv = 2;
        } else if ((b & 0xF0u) == 0xE0u) {
            adv = 3;
        } else if ((b & 0xF8u) == 0xF0u) {
            adv = 4;
        }
        if (i + adv > len) {
            adv = len - i;
        }
        i += adv;
        cps++;
        if (adv > 1u) {
            multi++;
        }
        hash ^= (uint64_t)adv;
        hash *= 1099511628211ULL;
    }
    free(buf);
    printf("%llu %llu %llu %016llx\n",
           (unsigned long long)cps, (unsigned long long)ascii,
           (unsigned long long)multi, (unsigned long long)hash);
    return 0;
}
