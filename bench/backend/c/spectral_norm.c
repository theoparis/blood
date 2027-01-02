#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { MAX_N = 1024 };

static double eval_a(int i, int j) {
    double ii = (double)i;
    double jj = (double)j;
    double s = ii + jj;
    return 1.0 / (s * (s + 1.0) / 2.0 + ii + 1.0);
}

static void eval_a_times_u(int n, const double *u, double *out) {
    for (int i = 0; i < n; i++) {
        double t = 0.0;
        for (int j = 0; j < n; j++) {
            t += eval_a(i, j) * u[j];
        }
        out[i] = t;
    }
}

static void eval_at_times_u(int n, const double *u, double *out) {
    for (int i = 0; i < n; i++) {
        double t = 0.0;
        for (int j = 0; j < n; j++) {
            t += eval_a(j, i) * u[j];
        }
        out[i] = t;
    }
}

static void eval_ata_times_u(int n, const double *u, double *out, double *scratch) {
    eval_a_times_u(n, u, scratch);
    eval_at_times_u(n, scratch, out);
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    int n = small ? 100 : 1000;
    double u[MAX_N];
    double v[MAX_N];
    double scratch[MAX_N];
    for (int i = 0; i < n; i++) {
        u[i] = 1.0;
        v[i] = 0.0;
    }
    for (int iter = 0; iter < 10; iter++) {
        eval_ata_times_u(n, u, v, scratch);
        eval_ata_times_u(n, v, u, scratch);
    }
    double vbv = 0.0;
    double vv = 0.0;
    for (int i = 0; i < n; i++) {
        vbv += u[i] * v[i];
        vv += v[i] * v[i];
    }
    double result = sqrt(vbv / vv);
    uint64_t bits = 0;
    memcpy(&bits, &result, sizeof(bits));
    printf("%.9f 0x%016llx\n", result, (unsigned long long)bits);
    return 0;
}
