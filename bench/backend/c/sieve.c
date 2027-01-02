#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    uint32_t limit = small ? 100000u : 10000000u;
    uint8_t *composite = (uint8_t *)calloc((size_t)limit + 1, 1);
    if (!composite) {
        return 1;
    }
    uint64_t count = 0;
    for (uint32_t i = 2; i <= limit; i++) {
        if (!composite[i]) {
            count++;
            uint64_t ii = (uint64_t)i;
            if (ii * ii <= (uint64_t)limit) {
                for (uint64_t j = ii * ii; j <= (uint64_t)limit; j += ii) {
                    composite[j] = 1;
                }
            }
        }
    }
    free(composite);
    printf("%llu\n", (unsigned long long)count);
    return 0;
}
