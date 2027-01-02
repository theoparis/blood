#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint64_t fnv_byte(uint64_t h, uint8_t b) {
    h ^= (uint64_t)b;
    return h * 1099511628211ULL;
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    int n = small ? 200 : 1500;
    uint64_t hash = 14695981039346656037ULL;
    uint64_t byte_count = 0;
    uint8_t byte_acc = 0;
    int bit_num = 0;
    const int max_iter = 50;

    for (int y = 0; y < n; y++) {
        double ci = 2.0 * (double)y / (double)n - 1.0;
        for (int x = 0; x < n; x++) {
            double cr = 2.0 * (double)x / (double)n - 1.5;
            double zr = 0.0;
            double zi = 0.0;
            double tr = 0.0;
            double ti = 0.0;
            int bit = 1;
            for (int i = 0; i < max_iter; i++) {
                zi = 2.0 * zr * zi + ci;
                zr = tr - ti + cr;
                tr = zr * zr;
                ti = zi * zi;
                if (tr + ti > 4.0) {
                    bit = 0;
                    break;
                }
            }
            byte_acc = (uint8_t)((byte_acc << 1) | (uint8_t)bit);
            bit_num++;
            if (bit_num == 8) {
                hash = fnv_byte(hash, byte_acc);
                byte_count++;
                byte_acc = 0;
                bit_num = 0;
            }
        }
    }
    if (bit_num != 0) {
        byte_acc = (uint8_t)(byte_acc << (8 - bit_num));
        hash = fnv_byte(hash, byte_acc);
        byte_count++;
    }
    printf("0x%016llx %llu\n", (unsigned long long)hash, (unsigned long long)byte_count);
    return 0;
}
