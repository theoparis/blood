#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int fannkuch(int n, int64_t *checksum_out) {
    int perm1[16];
    int perm[16];
    int count[16];
    int maxflips = 0;
    int64_t checksum = 0;
    int permcount = 0;
    int r = n;
    for (int i = 0; i < n; i++) {
        perm1[i] = i;
    }
    for (;;) {
        while (r != 1) {
            count[r - 1] = r;
            r--;
        }
        for (int i = 0; i < n; i++) {
            perm[i] = perm1[i];
        }
        int flips = 0;
        while (perm[0] != 0) {
            int k = perm[0] + 1;
            for (int i = 0; i < (k >> 1); i++) {
                int t = perm[i];
                perm[i] = perm[k - 1 - i];
                perm[k - 1 - i] = t;
            }
            flips++;
        }
        if (flips > maxflips) {
            maxflips = flips;
        }
        checksum += (permcount % 2 == 0) ? flips : -flips;
        permcount++;
        for (;;) {
            if (r == n) {
                *checksum_out = checksum;
                return maxflips;
            }
            int perm0 = perm1[0];
            for (int i = 0; i < r; i++) {
                perm1[i] = perm1[i + 1];
            }
            perm1[r] = perm0;
            count[r]--;
            if (count[r] > 0) {
                break;
            }
            r++;
        }
    }
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    int n = small ? 7 : 10;
    int64_t checksum = 0;
    int maxflips = fannkuch(n, &checksum);
    printf("%d %lld\n", maxflips, (long long)checksum);
    return 0;
}
